"""Symmetrize Layers on a bone group named for a side (a bone layer, Leg_L) makes its other side as a whole, as a sided
group does: Leg_R beside it, mirrored across the bone layer around it, its bones mirrored with their other side's names,
their keys and its own actions going across, the drawings inside on the new bones. A bone hanging from a bone of a bone
layer around the copy hangs from that bone's other side (hips has none, so it stays hips; clavicle_L's is clavicle_R),
as it does inside a sided plain group. A bone group with only bones goes by where its bones are. Run again, the copy
keeps its id and its bones'.

Run with:  OpenAnimate --background --python tests/test_symmetrize_bone_group.py
"""
import math

import oanim

doc = oanim.data.document
layers = oanim.data.layers
ops = oanim.ops


def find(name):
    return next(l for l in layers.all() if l.name == name)


def has(name):
    return any(l.name == name for l in layers.all())


def bone(layer, name):
    return next(b for b in find(layer).bones if b["name"] == name)


def head(layer, name):
    l = find(layer)
    return l.to_document(l.bone_pose(name)[:2])


def tail(layer, name):
    l = find(layer)
    return l.to_document(l.bone_pose(name)[2:])


def close(a, b, eps=1e-3):
    return all(abs(x - y) < eps for x, y in zip(a, b))


def mirrored(a, b, eps=1e-3):
    return abs(a[0] + b[0]) < eps and abs(a[1] - b[1]) < eps


def settle(frame=None):
    now = doc.frame_current if frame is None else frame
    doc.frame_current = now + 1
    doc.frame_current = now


def fresh():
    ops.wm.read_homefile()
    doc.frame_current = 0


def bone_group(name, parent):
    assert ops.layer.new_bone() == {'FINISHED'}
    layers.active.name = name
    assert ops.layer.move_to_group(group=str(find(parent).id)) == {'FINISHED'}
    layers.active = find(name)


def drawing(name, parent, points):
    ops.layer.new()
    layers.active.name = name
    layers.active.add_curve(points)
    assert ops.layer.move_to_group(group=str(find(parent).id)) == {'FINISHED'}
    layers.active = find(name)
    assert ops.weight.automatic() == {'FINISHED'}


def body():
    fresh()
    assert ops.layer.new_bone() == {'FINISHED'}
    layers.active.name = "Body"
    ops.armature.bone_add(name="hips", head_x="0", head_y="0", tail_x="0", tail_y="1", parent="")
    ops.armature.bone_add(name="clavicle_L", head_x="0.2", head_y="1", tail_x="0.8", tail_y="1", parent="")
    ops.armature.bone_add(name="clavicle_R", head_x="-0.2", head_y="1", tail_x="-0.8", tail_y="1", parent="")


def symmetrize(name, **kw):
    doc.frame_current = 0
    doc.action = ""
    layers.active = find(name)
    for l in layers.all():
        l.selected = False
    assert ops.layer.symmetrize(direction="POSITIVE_TO_NEGATIVE", **kw) == {'FINISHED'}
    settle(0)


# --- A sided bone group goes as a whole --------------------------------------------------------------------------------
body()
bone_group("Leg_L", "Body")
ops.armature.bone_add(name="thigh_L", head_x="0.5", head_y="0", tail_x="0.5", tail_y="-1", parent="")
ops.armature.bone_add(name="shin_L", head_x="0.5", head_y="-1", tail_x="0.7", tail_y="-2", parent="thigh_L")
drawing("LegArt_L", "Leg_L", [(0.5, -0.2), (0.55, -1.0), (0.65, -1.8)])
layers.active = find("Leg_L")
find("Leg_L").select_bone("thigh_L")
assert ops.armature.bone_parent_set(bone="thigh_L", parent="hips", parent_layer=str(find("Body").id)) == {'FINISHED'}
settle(0)
assert bone("Leg_L", "thigh_L")["outer_parent"] == ("Body", "hips")
thigh_rest = bone("Leg_L", "thigh_L")["setup_angle"]
doc.frame_current = 10
find("Leg_L").bone_set("thigh_L", angle=thigh_rest + 0.4)
settle()
doc.frame_current = 0
layers.active = find("Leg_L")
assert ops.anim.action_new(name="shin_L", action_bone="1") == {'FINISHED'}
doc.frame_current = 10
find("Leg_L").bone_set("shin_L", angle=bone("Leg_L", "shin_L")["setup_angle"] + 0.5)
settle()
symmetrize("Leg_L")

assert has("Leg_R"), [l.name for l in layers.all()]
body_kids = [l.name for l in find("Body").children]
assert "Leg_R" in body_kids and "Leg_L" in body_kids, ("beside it", body_kids)
assert find("Leg_R").type == 'BONE'
assert [b["name"] for b in find("Leg_R").bones] == ["thigh_R", "shin_R"], find("Leg_R").bones
assert [b["name"] for b in find("Leg_L").bones] == ["thigh_L", "shin_L"], "the source keeps its own"
for b in ("thigh", "shin"):
    assert mirrored(head("Leg_L", b + "_L"), head("Leg_R", b + "_R")), (b, head("Leg_L", b + "_L"), head("Leg_R", b + "_R"))
    assert mirrored(tail("Leg_L", b + "_L"), tail("Leg_R", b + "_R")), (b, tail("Leg_L", b + "_L"), tail("Leg_R", b + "_R"))
kids = [l.name for l in find("Leg_R").children]
assert kids == ["LegArt_R"], ("its drawing goes with it, not beside the source's", kids,
                              [l.name for l in find("Leg_L").children])
assert [l.name for l in find("Leg_L").children] == ["LegArt_L"]
assert [a["name"] for a in find("Leg_R").actions] == ["shin_R"], find("Leg_R").actions
# Hanging from the hips (no other side), resting where it was mirrored.
assert bone("Leg_R", "thigh_R")["outer_parent"] == ("Body", "hips"), bone("Leg_R", "thigh_R")["outer_parent"]

# Its keys mirrored: the thigh turns the other way by as much.
settle(10)
turn_l = bone("Leg_L", "thigh_L")["angle"] - bone("Leg_L", "thigh_L")["setup_angle"]
turn_r = bone("Leg_R", "thigh_R")["angle"] - bone("Leg_R", "thigh_R")["setup_angle"]
assert abs(turn_l - 0.4) < 1e-4 and abs(turn_r + 0.4) < 1e-4, (turn_l, turn_r)
assert mirrored(tail("Leg_L", "shin_L"), tail("Leg_R", "shin_R")), "posed mirrored too"
# Its own action, its keys mirrored.
doc.action = "shin_R"
settle(10)
shin_r = bone("Leg_R", "shin_R")
assert abs(shin_r["angle"] - shin_r["setup_angle"] + 0.5) < 1e-4, shin_r
doc.action = ""
settle(0)

# The drawing inside is on the new bones: turning thigh_R moves it, thigh_L doesn't.
doc.frame_current = 20
settle()
art = find("LegArt_R")
was = art.to_document(art.evaluated()[0][2])
find("Leg_L").bone_set("thigh_L", angle=thigh_rest + 1.0)
settle()
art = find("LegArt_R")
assert close(art.to_document(art.evaluated()[0][2]), was), "the right leg's drawing doesn't follow the left thigh"
find("Leg_R").bone_set("thigh_R", angle=bone("Leg_R", "thigh_R")["setup_angle"] - 1.0)
settle()
art = find("LegArt_R")
assert not close(art.to_document(art.evaluated()[0][2]), was, 0.05), "it follows the right thigh"

# Both thighs follow the hips.
doc.frame_current = 30
settle()
was_l, was_r = head("Leg_L", "thigh_L"), head("Leg_R", "thigh_R")
find("Body").bone_set("hips", angle=bone("Body", "hips")["setup_angle"] + math.pi / 2)
settle()
now_l, now_r = head("Leg_L", "thigh_L"), head("Leg_R", "thigh_R")
assert close(now_l, (0.0, 0.5)) and close(now_r, (0.0, -0.5)), ("turned a quarter about the hips", now_l, now_r)
settle(0)

# Run again, it is remade in place: the same layer and bone ids.
leg_r_id = find("Leg_R").id
bone_ids = [b["id"] for b in find("Leg_R").bones]
symmetrize("Leg_L")
assert find("Leg_R").id == leg_r_id
assert [b["id"] for b in find("Leg_R").bones] == bone_ids
assert sum(1 for l in layers.all() if l.name.startswith("Leg_R")) == 1, [l.name for l in layers.all()]
assert bone("Leg_R", "thigh_R")["outer_parent"] == ("Body", "hips")

# --- A bone hanging from a sided bone hangs from its other side --------------------------------------------------------
body()
bone_group("Arm_L", "Body")
ops.armature.bone_add(name="upper_L", head_x="0.8", head_y="1", tail_x="1.5", tail_y="0.6", parent="")
find("Arm_L").select_bone("upper_L")
assert ops.armature.bone_parent_set(bone="upper_L", parent="clavicle_L", parent_layer=str(find("Body").id)) == {'FINISHED'}
settle(0)
symmetrize("Arm_L")
assert bone("Arm_R", "upper_R")["outer_parent"] == ("Body", "clavicle_R"), bone("Arm_R", "upper_R")["outer_parent"]
assert mirrored(head("Arm_L", "upper_L"), head("Arm_R", "upper_R"))
assert mirrored(tail("Arm_L", "upper_L"), tail("Arm_R", "upper_R"))
doc.frame_current = 10
find("Body").bone_set("clavicle_R", angle=bone("Body", "clavicle_R")["setup_angle"] + 0.5)
settle()
assert not close(head("Arm_R", "upper_R"), (-0.8, 1.0), 0.05), "it follows clavicle_R"
assert close(head("Arm_L", "upper_L"), (0.8, 1.0)), "the left arm stays"

# --- Inside a sided plain group, it keeps hanging too ------------------------------------------------------------------
body()
ops.layer.new_group()
layers.active.name = "Foot_L"
assert ops.layer.move_to_group(group=str(find("Body").id)) == {'FINISHED'}
bone_group("FootRig", "Foot_L")
ops.armature.bone_add(name="toe_L", head_x="0.6", head_y="-2", tail_x="1.0", tail_y="-2", parent="")
find("FootRig").select_bone("toe_L")
assert ops.armature.bone_parent_set(bone="toe_L", parent="hips", parent_layer=str(find("Body").id)) == {'FINISHED'}
settle(0)
symmetrize("Foot_L")
rig_r = next(l for l in find("Foot_R").children if l.type == 'BONE')
toe = next(b for b in rig_r.bones if b["name"] == "toe_R")
assert toe["outer_parent"] == ("Body", "hips"), toe["outer_parent"]
assert mirrored(head("FootRig", "toe_L"), rig_r.to_document(rig_r.bone_pose("toe_R")[:2]))

# --- A bone group with only bones goes by its bones ------------------------------------------------------------------
fresh()
assert ops.layer.new_bone() == {'FINISHED'}
layers.active.name = "Tail_L"
ops.armature.bone_add(name="tip_L", head_x="1", head_y="0", tail_x="2", tail_y="0.5", parent="")
symmetrize("Tail_L")
assert has("Tail_R"), [l.name for l in layers.all()]
assert mirrored(head("Tail_L", "tip_L"), head("Tail_R", "tip_R"))
assert mirrored(tail("Tail_L", "tip_L"), tail("Tail_R", "tip_R"))

print("Symmetrize bone group tests passed")
