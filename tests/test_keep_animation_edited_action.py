"""Keep Animation looks through every action a drawing plays in and comes back: it must come back to the action being
edited (whoever's it is, even when another bone layer has one of the same name) and leave its keys as they were, frame
0's too. A Keep Animation edit that does nothing (CANCELLED) changes nothing at all.

Run with:  OpenAnimate --background --python tests/test_keep_animation_edited_action.py
"""

import json
import os
import tempfile
import zipfile

import oanim

doc = oanim.data.document
layers = oanim.data.layers
ops = oanim.ops
tmp = tempfile.mkdtemp()
doc.frame_current = 0


def bone_rig(name, bone, art_points):
    assert ops.layer.new_bone() == {'FINISHED'}
    rig = layers.active
    rig.name = name
    ops.armature.bone_add(name=bone, head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
    ops.layer.new()
    art = layers.active
    assert ops.layer.move_to_group(group=str(rig.id)) == {'FINISHED'}
    art = next(l for l in layers.all() if l.id == art.id)
    art.add_curve(art_points)
    return rig, art


rig_a, art = bone_rig("A", "a", [(0.2, 0.2), (0.5, 0.5), (0.8, 0.8)])
rig_b, mark = bone_rig("B", "b", [(0.2, -0.2), (0.5, -0.5), (0.8, -0.8)])
rig_a = next(l for l in layers.all() if l.id == rig_a.id)
rig_b = next(l for l in layers.all() if l.id == rig_b.id)
# Beside A, not inside it: bone layers one inside the other never share an action's name (since 2026-12-17).
layers.active = rig_b
assert ops.layer.move_to_group(group="0") == {'FINISHED'}
rig_b = next(l for l in layers.all() if l.id == rig_b.id)


def angle(rig, name):
    rig = next(l for l in layers.all() if l.id == rig.id)
    return next(b for b in rig.bones if b["name"] == name)["angle"]


def snap():
    p = os.path.join(tmp, "s.oanim")
    assert ops.wm.save_copy(filepath=p) == {'FINISHED'}
    return json.loads(zipfile.ZipFile(p).read("document.json"))["document"]


def layer_json(d, lid):
    stack = list(d["layers"])
    while stack:
        l = stack.pop()
        if l.get("id") == lid:
            return l
        stack += l.get("children", [])


# On the mainline B's bone turns the other way on frame 10. Both bone layers have an action called "wave", each turning
# its own bone on frame 10.
doc.frame_current = 10
rig_b.bone_set("b", angle=-0.2)
doc.frame_current = 11
for rig, bone, turn in ((rig_a, "a", 0.3), (rig_b, "b", 0.5)):
    doc.frame_current = 0
    layers.active = rig
    assert ops.anim.action_new(name="wave") == {'FINISHED'} and doc.action == "wave"
    doc.frame_current = 10
    rig.bone_set(bone, angle=turn)
    doc.frame_current = 11
doc.frame_current = 0
rest_b = angle(rig_b, "b")

# Editing B's wave, on frame 0: keys put on B's drawing there alone (nothing keyed after frame 0).
doc.frame_current = 0
layers.active = mark
ops.mesh.select_none()
mark.select_points([1, 2])
assert ops.anim.keyframe_insert() == {'FINISHED'}
doc.frame_current = 10
assert abs(angle(rig_b, "b") - rest_b - 0.5) < 1e-4, "B's wave is being edited"
doc.frame_current = 0
keyed = layer_json(snap(), mark.id)["drawing"]["curves"][0]["points"][1]
assert "curvature_keys" in keyed, keyed

# Remove Weights from A's drawing, whose points have none: nothing to do, so nothing changes.
layers.active = art
ops.mesh.select_none()
art.select_points([0, 1])
before = snap()
r = ops.weight.remove(keep_animation="1")
assert r == {'CANCELLED'}, r
assert doc.action == "wave"
doc.frame_current = 10
assert abs(angle(rig_b, "b") - rest_b - 0.5) < 1e-4, "still in B's wave, not A's: " + str(angle(rig_b, "b"))
doc.frame_current = 0
after = snap()
assert layer_json(after, mark.id) == layer_json(before, mark.id), "B's drawing kept its frame 0 keys"
assert after == before, "a cancelled Keep Animation edit changed nothing"

# Parent to Bone keeping the animation, refused (b is B's bone, not A's): nothing changes either.
r = ops.layer.parent_bone_set(bone="b", keep_animation="1")
assert r == {'CANCELLED'}, r
doc.frame_current = 10
assert abs(angle(rig_b, "b") - rest_b - 0.5) < 1e-4, "still in B's wave after Parent to Bone"
doc.frame_current = 0
assert snap() == before, "a cancelled Parent to Bone changed nothing"

# One that does something (A's drawing given to bone a): B's action and its frame 0 keys stay as they were too.
rig_a = next(l for l in layers.all() if l.id == rig_a.id)
rig_a.select_bone("a")
layers.active = art
art.select_points([0, 1, 2])
r = ops.weight.assign(weight="1.0", keep_animation="1")
assert r == {'FINISHED'}, r
assert doc.action == "wave"
doc.frame_current = 10
assert abs(angle(rig_b, "b") - rest_b - 0.5) < 1e-4, "still in B's wave after a Keep Animation edit"
doc.frame_current = 0
assert layer_json(snap(), mark.id) == layer_json(before, mark.id), "B's drawing kept its frame 0 keys"

# --- Keep Animation while an action that poses frame 0 is open: its frame 0 is kept as its other frames are ----------------------
import math


def posed_rig():
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current, doc.auto_key, doc.auto_freeze_keys = 0, True, False
    ops.layer.new_bone()
    rig = layers.active
    rig.name = "Rig"
    for name, head, tail, up in (("Arm", (0, 0), (1, 0), ""), ("Fore", (1, 0), (2, .2), "Arm")):
        assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]),
                                     tail_y=str(tail[1]), parent=up) == {'FINISHED'}
        ops.armature.select_none()
    ops.layer.new()
    cup = layers.active
    cup.name = "Cup"
    cup.add_curve([(1, 0), (1.3, 0), (1.3, .3), (1, .3)], closed=True, fill=True)
    if cup.parent is None:
        assert ops.layer.move_to_group(group=str(named_layer("Rig").id)) == {'FINISHED'}
    doc.frame_current = 9
    named_layer("Cup").location_x = .2
    named_layer("Cup").set_point(1, (1.4, 0))
    named_layer("Rig").bone_set("Fore", angle=.5, scale=(1.1, 1.1))
    doc.frame_current = 0
    layers.active = named_layer("Rig")
    assert ops.anim.action_new(name="Act") == {'FINISHED'}


def named_layer(name):
    return next(l for l in layers.all() if l.name == name)


def in_act(frame, mode="POSE"):
    ops.anim.action_set(name="")
    doc.frame_current = 0
    oanim.wm.set_edit_mode("EDIT")
    layers.active = named_layer("Rig")
    assert ops.anim.action_set(name="Act", layer=str(named_layer("Rig").id)) == {'FINISHED'}
    doc.frame_current = frame
    if frame == 0:
        oanim.wm.set_edit_mode("POSE")
        oanim.wm.set_edit_mode(mode)


def fore_way(frame):
    in_act(frame)
    b = next(b for b in named_layer("Rig").bones if b["name"] == "Fore")
    return math.atan2(b["tail"][1] - b["head"][1], b["tail"][0] - b["head"][0])


def cup_shown(frame):
    in_act(frame)
    return [tuple(p[:2]) for p in named_layer("Cup").shown()[0]]


for what in ("inherit_rotation", "weights"):
    posed_rig()
    doc.frame_current = 0
    oanim.wm.set_edit_mode("POSE")
    named_layer("Rig").bone_set("Arm", angle=.9)
    doc.frame_current = 8
    named_layer("Rig").bone_set("Arm", angle=.3)
    look = fore_way if what == "inherit_rotation" else cup_shown
    was = {f: look(f) for f in (0, 8)}
    assert ops.anim.action_set(name="") == {'FINISHED'}
    in_act(0, "EDIT")
    if what == "inherit_rotation":
        layers.active = named_layer("Rig")
        named_layer("Rig").select_bone("Fore")
        assert ops.armature.bone_relations_set(bone="Fore", keep_animation="1", inherit_rotation="0") == {'FINISHED'}
    else:
        layers.active = named_layer("Cup")
        ops.mesh.select_all()
        named_layer("Rig").select_bone("Arm")
        assert ops.weight.automatic(keep_animation="1") == {'FINISHED'}
    assert doc.action == "Act"
    for f in (0, 8):
        now = look(f)
        off = abs(math.remainder(now - was[f], 2 * math.pi)) if what == "inherit_rotation" else max(
            math.dist(p, q) for p, q in zip(now, was[f]))
        assert off < 5e-3, (what, "frame", f, "of the open action is off by", off)

print("test_keep_animation_edited_action: ok")
