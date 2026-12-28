"""A key of an IK End's path deleted takes the chain's poses there with it: what an IK End with Keep Angle holds level (a hand, a
foot) keeps the way it points on every frame, though it was never keyed by hand. Its own key left from the drag turned it.

Run with:  OpenAnimate --background --python tests/test_ik_path_key_delete.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}


def scene(poses=((8, 1.5, -.8), (14, .4, -.4), (20, 1.5, -.6), (30, 1.2, 0))):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    for name, a, b, parent in (("Up", 0, 1, ""), ("Lo", 1, 1.7, "Up"), ("Hand", 1.7, 2.1, "Lo")):
        assert ops.armature.bone_add(name=name, head_x=str(a), head_y="-1", tail_x=str(b), tail_y="-1", parent=parent) == FIN
    assert ops.armature.ik_end_add(bone="Lo") == FIN
    assert ops.armature.ik_pin_set(bone="Lo", type="IK_END", to="SCENE") == FIN
    for doc.frame_current, x, y in poses:
        assert ops.armature.ik_drag(bone="Lo", type="IK_END", x=str(x), y=str(y)) == FIN


def turns(frames=(8, 11, 14, 17, 20, 30)):
    out = {}
    for f in frames:
        doc.frame_current = 0
        doc.frame_current = f
        hand = next(b for b in layers["Rig"].bones if b["name"] == "Hand")
        (ax, ay), (bx, by) = hand["head"], hand["tail"]
        out[f] = math.degrees(math.atan2(by - ay, bx - ax))
    return out


for how in ("path", "keys", "bones", "timeline", "diamond"):
    scene()
    was = turns()
    assert max(abs(v) for v in was.values()) < 1, was
    doc.frame_current = 14
    if how == "path":
        doc.motion_paths = doc.path_all = True
        ops.wm.tool_motion_path()
        assert ops.anim.motion_path_key_delete(frame="14", layer=str(layers["Rig"].id), bone="Lo", ik="1") == FIN
    elif how == "keys":
        # (Picked on the path, X.)
        doc.motion_paths = doc.path_all = True
        ops.wm.tool_motion_path()
        ops.armature.select_none()
        layers["Rig"].select_bone("Lo")
        ops.anim.keys_deselect_all()
        assert ops.anim.keys_select(frame_start="14", frame_end="14", layers=str(layers["Rig"].id), picked_bones="1") == FIN
        assert ops.anim.motion_path_keys_delete() == FIN
    elif how == "diamond":
        paths = "|".join(f'bones["{b}"].{c}' for b in ("Up", "Lo") for c in ("angle", "position", "scale"))
        assert ops.anim.keyframe_toggle(layer=str(layers["Rig"].id), paths=paths) == FIN
    else:
        ops.armature.select_none()
        layers["Rig"].select_bone("Lo")
        layers["Rig"].select_bone("Up", extend=True)
        if how == "bones":
            assert ops.anim.keyframe_delete() == FIN
        else:
            # (X over the timeline: only the picked bones' keys, the hand's stays.)
            ops.anim.keys_deselect_all()
            assert ops.anim.keys_select(frame_start="14", frame_end="14", layers=str(layers["Rig"].id), picked_bones="1") == FIN
            assert ops.anim.keys_delete() == FIN
    now = turns()
    # (A few degrees between keys further apart: it is held by its own keys there.)
    assert max(abs(v) for v in now.values()) < 3, (how, was, now)

# --- The path's last key: the hand points as if it had never been there (it eased on past where the chain stops, leaning before it)
POSES = ((12, .8, -.3), (20, .6, -1.6), (27, 1.4, -1.1))
frames = (6, 12, 14, 16, 18, 20, 24, 27, 30)
scene(POSES[:2])
never = turns(frames)
for how in ("path", "timeline"):
    scene(POSES)
    doc.frame_current = 27
    ops.armature.select_none()
    layers["Rig"].select_bone("Lo")
    layers["Rig"].select_bone("Up", extend=True)
    if how == "path":
        doc.motion_paths = doc.path_all = True
        ops.wm.tool_motion_path()
        assert ops.anim.motion_path_key_delete(frame="27", layer=str(layers["Rig"].id), bone="Lo", ik="1") == FIN
    else:
        ops.anim.keys_deselect_all()
        assert ops.anim.keys_select(frame_start="27", frame_end="27", layers=str(layers["Rig"].id), picked_bones="1") == FIN
        assert ops.anim.keys_delete() == FIN
    now = turns(frames)
    assert max(abs(now[f] - never[f]) for f in frames) < .1, (how, never, now)

# --- The key of one of the chain's bones deleted, the other's kept: the hand stays level there and after (between the keys it was
# never quite so, the chain going another way). And a path's last two keys at once: as if never there
for alone in ("Up", "Lo"):
    for at in (14, 30):
        scene()
        doc.frame_current = at
        ops.armature.select_none()
        layers["Rig"].select_bone(alone)
        ops.anim.keys_deselect_all()
        assert ops.anim.keys_select(frame_start=str(at), frame_end=str(at), layers=str(layers["Rig"].id), picked_bones="1") == FIN
        assert ops.anim.keys_delete() == FIN
        now = turns((8, 14, 20, 30, 34))
        assert max(abs(v) for v in now.values()) < .1, (alone, at, now)
scene(POSES[:1])
never = turns(frames)
scene(POSES)
ops.armature.select_none()
layers["Rig"].select_bone("Lo")
layers["Rig"].select_bone("Up", extend=True)
ops.anim.keys_deselect_all()
for i, at in enumerate(("20", "27")):
    assert ops.anim.keys_select(frame_start=at, frame_end=at, extend=str(i), layers=str(layers["Rig"].id), picked_bones="1") == FIN
assert ops.anim.keys_delete() == FIN
now = turns(frames)
assert max(abs(now[f] - never[f]) for f in frames) < 2, (never, now)

print("test_ik_path_key_delete: all passed")
