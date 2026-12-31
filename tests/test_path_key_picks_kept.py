"""With the Motion Path tool, one of a bone's keys picked in the timeline stays the only one picked: the key header drawing or
acting doesn't pick the bone's other keys on that frame, so Delete takes the one picked. And with nothing picked any more, Path
Timing shows the stretch under the playhead, the one the key header and the rows name, not the one last picked on.

Run with:  OpenAnimate --background --python tests/test_path_key_picks_kept.py
"""

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
DONE = {'FINISHED'}
FRAMES = (8, 16, 28, 40)


def fresh(playhead):
    ops.wm.read_homefile(confirmed="1")
    doc.auto_key = True
    assert ops.layer.new_bone() == DONE
    rig = layers.active
    assert ops.armature.bone_add(name="arm", head_x="0", head_y="0", tail_x=".5", tail_y="0", parent="") == DONE
    for f in FRAMES:
        doc.frame_current = f
        rig.bone_set("arm", angle=f * .03, position=(f * .02, .3 if f % 16 else -.2))
    doc.frame_current = playhead
    rig.select_bone("arm")
    ops.wm.tool_motion_path()
    ops.anim.motion_path_brush_set(brush="EDIT_TIMING")
    ops.anim.keys_deselect_all()
    return rig


def picked(rig, channel):
    return [k["frame"] for k in rig.keyframes('bones["arm"].' + channel) if k["selected"]]


def frames(rig, channel):
    return [k["frame"] for k in rig.keyframes('bones["arm"].' + channel) if k["frame"]]


# --- One channel's key picked before the playhead stays the only one ---------------------------------------------------------
for channel, other in (("angle", "position"), ("position", "angle")):
    rig = fresh(12)
    assert ops.anim.keys_select(frame_start="8", layers=str(rig.id), path='bones["arm"].' + channel) == DONE
    assert (picked(rig, channel), picked(rig, other)) == ([8], [])
    wm.timeline_key_header_call("anim.keys_interpolation_set", interp="LINEAR")
    assert (picked(rig, channel), picked(rig, other)) == ([8], []), (channel, picked(rig, channel), picked(rig, other))
    assert ops.anim.keys_delete() == DONE
    assert (frames(rig, channel), frames(rig, other)) == ([16, 28, 40], [8, 16, 28, 40]), channel

# --- Nothing picked: Path Timing, the header and the rows on one stretch -----------------------------------------------------
rig = fresh(20)
span = lambda: (wm.motion_path_timing_panel()["start"], wm.motion_path_timing_panel()["end"])
assert span() == tuple(wm.timeline_key_header()["span"]) == (16, 28)
assert ops.anim.motion_path_select(layer=str(rig.id), bone="arm", head="1", frame="16") == DONE
assert span() == tuple(wm.timeline_key_header()["span"]) == (16, 28), "a key picked: its stretch on the playhead's side"
ops.anim.keys_deselect_all()
assert span() == tuple(wm.timeline_key_header()["span"]) == (16, 28), (span(), wm.timeline_key_header()["span"])
# Stepped to by the panel's own arrow, it is shown until the frame changes.
assert ops.anim.motion_path_timing_step(step="1") == DONE
assert span() == (28, 40)

print("path key picks kept: ok")
