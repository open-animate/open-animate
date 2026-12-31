"""The Motion Path tool shows the paths it edits by itself, leaving Motion Paths as it was: off, they show while it is
the tool and go with it. A 2 Axis Controller that is only a slider (sides across or sides up and down, its knob kept in
the box) has no motion path; its row's timing can still be picked.

Run with:  OpenAnimate --background --python tests/test_motion_path_tool_toggle.py
"""

import oanim

ops, doc, layers, wm = oanim.ops, oanim.data.document, oanim.data.layers, oanim.wm
DONE = {'FINISHED'}
assert ops.wm.read_homefile() == DONE
doc.auto_key = True
doc.auto_freeze_keys = False


def labels():
    return [p["label"] for p in wm.motion_paths()]


# --- The tool leaves Motion Paths as it was ---------------------------------------------------------------------------
assert ops.layer.new() == DONE
ball = layers.active
ball.name = "Ball"
ball.add_curve([(0.0, 0.0), (0.5, 0.0)])
ops.mesh.select_none()
for f, x in ((10, 0.0), (30, 1.0)):
    doc.frame_current = f
    ball.location_x = x
assert not doc.motion_paths and labels() == [], "off by default"
assert ops.wm.tool_motion_path() == DONE
assert not doc.motion_paths, "the tool doesn't turn Motion Paths on"
assert labels() == ["Ball"], ("the tool shows its paths all the same", labels())
assert ops.wm.tool_select() == DONE
assert not doc.motion_paths and labels() == [], ("they go with the tool", labels())
doc.motion_paths = True
assert ops.wm.tool_motion_path() == DONE and ops.wm.tool_select() == DONE
assert doc.motion_paths and labels() == ["Ball"], "turned on by hand, they stay on"
doc.motion_paths = False

# --- A controller that is only a slider has no path -------------------------------------------------------------------
doc.frame_current = 0
assert ops.layer.new_bone() == DONE
rig = layers.active
assert ops.armature.bone_add(name="stick", head_x="0", head_y="0", tail_x="1", tail_y="0") == DONE
ops.armature.select_none()
rig.select_bone("stick")
assert ops.armature.bone_convert(type="CONTROLLER_2D") == DONE
assert ops.layer.new() == DONE
face = layers.active
ops.layer.move_to_group(group=str(rig.id))
face.add_curve([(8.0, 8.0), (9.0, 8.0)])
for name in ("go_r", "go_l", "go_u"):
    assert ops.anim.action_new(name=name) == DONE
    doc.frame_current = 20
    face.set_point(0, (8.0, 9.0))
    doc.action = ""
    doc.frame_current = 0
layers.active = rig
ops.armature.select_none()
rig.select_bone("stick")


def side(which, action):
    assert ops.armature.controller_side(side=which, action=action) == DONE


assert ops.wm.tool_motion_path() == DONE
assert labels() == ["stick head"], ("no sides yet: a knob like any other", labels())
side("RIGHT", "go_r")
assert labels() == [], ("one side: a slider", labels())
side("LEFT", "go_l")
assert labels() == [], ("both sides across: still a slider", labels())
for f, x in ((10, 2.0), (30, 10.0)):
    doc.frame_current = f
    rig.bone_set("stick", knob=(x, 0.0))
doc.frame_current = 20
assert labels() == [], ("keyed, still none, nor the layer's origin in its place", labels())
row = 'bones["stick"].position'
assert [k["frame"] for k in rig.keyframes(row)][-2:] == [10, 30], rig.keyframes(row)
assert ops.anim.timeline_stretch_pick(frame="20", layers=str(rig.id), path=row) == DONE
panel = wm.motion_path_timing_panel()
assert (panel["start"], panel["end"]) == (10, 30), ("its row's timing is still there to edit", panel)

# Play Path Range (Alt Space) still plays its keys' range.
assert ops.screen.animation_play_path_range() == DONE, "a slider's range plays"
assert wm.play_range() == (True, 10, 30), wm.play_range()
assert ops.screen.animation_cancel() == DONE and doc.frame_current == 20

rig.bone_set("stick", contain_knob=False)
assert labels() == ["stick head"], ("a knob let out of its box goes anywhere", labels())
rig.bone_set("stick", contain_knob=True)
assert labels() == []
side("UP", "go_u")
assert labels() == ["stick head"], ("two axes: a path", labels())
doc.motion_paths = True
assert ops.wm.tool_select() == DONE
assert labels() == ["stick head"]
side("UP", "")
assert labels() == [], ("a slider has none with Motion Paths on either", labels())

print("test_motion_path_tool_toggle: OK")
