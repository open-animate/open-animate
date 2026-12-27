"""Apply Pose as Rest Pose with Keep Animation, on a drawing (or a group of one) a bone moves as a whole while an action
bone's action moves it too: it shows where it did on every frame, its transform holding that alone, with no key on its
points.

Run with:  OpenAnimate --background --python tests/test_apply_rest_whole.py
"""

import json
import math
import os
import tempfile
import zipfile

import oanim

doc = oanim.data.document
layers = oanim.data.layers
ops = oanim.ops
FIN = {'FINISHED'}
FRAMES = (4, 12, 16)


def scene(grouped, action):
    """A drawing on Jaw (Deform: Layer), itself or by its group; turning Dial plays an action that moves it."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.auto_key = True
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    for name, head, tail, parent in (("Hip", (0, 0), (0, 0.6), ""), ("Jaw", (0, 0.6), (0, 1.2), "Hip"),
                                     ("Dial", (3, 0), (3.5, 0), "")):
        assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]),
                                     tail_y=str(tail[1]), parent=parent) == FIN
    ops.layer.new()
    layers.active.name = "Face"
    layers["Face"].add_curve([(-0.2, 0.8), (0.2, 0.8), (0.2, 1.2), (-0.2, 1.2)], closed=True, fill=True)
    if layers["Face"].parent is None:
        assert ops.layer.move_to_group(group=str(layers["Rig"].id)) == FIN
    layers.active = layers["Face"]
    if grouped:
        assert ops.layer.group() == FIN
        layers.active.name = "Head"
    assert ops.layer.parent_bone_set(bone="Jaw", deform="LAYER") == FIN
    layers.active = layers["Rig"]
    layers["Rig"].select_bone("Dial")
    assert ops.armature.bone_turn_action_new(direction="CCW") == FIN
    doc.frame_current = 10
    if action == "slide":
        layers["Face"].location_y = -0.5
    elif action == "turn":
        layers["Face"].rotation = 0.5
    else:
        bone = next(b for b in layers["Rig"].bones if b["name"] == action)
        layers["Rig"].bone_set(action, angle=bone["angle"] + 0.5)
    doc.frame_current = 0
    assert ops.anim.action_set(name="") == FIN
    for frame, hip, dial in ((4, 1.1, 1.2), (12, 1.2, 0.6)):
        doc.frame_current = frame
        layers["Rig"].bone_set("Jaw", angle=2.0 - hip)
        layers["Rig"].bone_set("Hip", angle=hip)
        layers["Rig"].bone_set("Dial", angle=dial)
    doc.frame_current = 0


def shown():
    out = {}
    for frame in FRAMES:
        doc.frame_current = frame
        out[frame] = layers["Face"].shown()[0]
    doc.frame_current = 0
    return out


def points_with_keys():
    """How many points of any drawing hold keys, in the document as saved."""
    with tempfile.TemporaryDirectory() as folder:
        path = os.path.join(folder, "copy.oanim")
        assert ops.wm.save_copy(filepath=path) == FIN
        saved = json.loads(zipfile.ZipFile(path).read("document.json"))

    def count(value):
        if isinstance(value, dict):
            return sum(1 for k, v in value.items() if k.startswith("pos_keys") and v) + sum(map(count, value.values()))
        return sum(map(count, value)) if isinstance(value, list) else 0

    return count(saved)


for grouped in (False, True):
    for action in ("slide", "turn", "Jaw", "Hip"):
        scene(grouped, action)
        was = shown()
        doc.frame_current = 4
        layers.active = layers["Rig"]
        ops.armature.select_all()
        assert ops.armature.apply_pose_as_rest(keep_animation="1") == FIN
        now = shown()
        for frame in FRAMES:
            off = max(math.dist(p, q) for p, q in zip(was[frame], now[frame]))
            assert off < 1e-3, (grouped, action, frame, off)
        assert points_with_keys() == 0, (grouped, action, points_with_keys())

print("apply rest whole: ok")
