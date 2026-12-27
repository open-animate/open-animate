"""The timeline's rows (Animated, the default) list only what has keys: a bone with keys has a row, one without has
none, a layer with nothing keyed none at all. The rows ask each channel only whether it has keys (layers_any_key, not
a count of them per frame: a big drawing's points made that most of a frame).

Run with:  OpenAnimate --background --python tests/test_timeline_unkeyed_rows.py
"""
import oanim

doc = oanim.data.document
layers = oanim.data.layers
wm = oanim.wm
ops = oanim.ops
doc.frame_current = 0
doc.auto_key = True
doc.timeline_only_selected = False


def names():
    return [r[1] for r in wm.timeline_rows()]


# A layer with nothing keyed: no row of its own.
ops.layer.new_bone()
still = layers.active
still.name = "still_rig"
ops.armature.bone_add(name="idle", head_x="0", head_y="0", tail_x="1", tail_y="0")
assert "still_rig" not in names() and "idle" not in names(), names()

# A rig with one bone keyed and one not.
ops.layer.new_bone()
rig = layers.active
rig.name = "rig"
ops.armature.bone_add(name="arm", head_x="0", head_y="0", tail_x="1", tail_y="0")
ops.armature.bone_add(name="leg", head_x="0", head_y="0", tail_x="0", tail_y="-1")
doc.frame_current = 10
rig.bone_set("arm", angle=0.5)  # auto-key: keyed as the frame changes
doc.frame_current = 0
listed = names()
assert "rig" in listed and "arm" in listed, listed
assert "leg" not in listed, ("a bone without keys has no row", listed)
assert "still_rig" not in listed and "idle" not in listed, ("a layer with nothing keyed has none", listed)
print("timeline unkeyed rows ok")
