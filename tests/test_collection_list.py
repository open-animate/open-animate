"""The Layer and Bone tabs' Collections list: a row's Rename renames the
collection everywhere (layer.collection_rename, one undo step; a name already taken gets a number), and Select Its
Members picks its layers in the Layers editor, the first active, and selects its bones in every bone layer, in place
of what was (layer.collection_select, no undo step, as selection never is).

Run with:  OpenAnimate --background --python tests/test_collection_list.py
"""

import oanim

doc = oanim.data.document
layers = oanim.data.layers
doc.frame_current = 0


def fresh(layer):
    return next(l for l in layers.all() if l.id == layer.id)


def drawing(name):
    oanim.ops.layer.new()
    layers.active.name = name
    return layers.active


oanim.ops.layer.new_bone()
rig = layers.active
rig.name = "Rig"
for i, b in enumerate(("arm", "leg", "head")):
    oanim.ops.armature.bone_add(name=b, head_x=str(i), head_y="0", tail_x=str(i), tail_y="1", parent="")
arm_l = drawing("Arm_L")
arm_r = drawing("Arm_R")
body = drawing("Body")
for l in (arm_l, arm_r):
    assert oanim.ops.layer.collection_link(layer=str(l.id), collection="Arms", on="1") == {'FINISHED'}
assert oanim.ops.layer.collection_link(layer=str(body.id), collection="Torso", on="1") == {'FINISHED'}
layers.active = fresh(rig)
assert oanim.ops.armature.bone_collection_link(bone="arm", collection="Arms") == {'FINISHED'}

# --- Rename: everywhere, one undo step.
assert oanim.ops.layer.collection_rename(collection="Arms", name="Limbs") == {'FINISHED'}
assert "Limbs" in oanim.data.collections and "Arms" not in oanim.data.collections, oanim.data.collections
assert fresh(arm_l).collections == ["Limbs"] and fresh(arm_r).collections == ["Limbs"]
assert next(b for b in fresh(rig).bones if b["name"] == "arm")["collections"] == ["Limbs"]
oanim.ops.ed.undo()
assert fresh(arm_l).collections == ["Arms"], ("one undo puts the name back", fresh(arm_l).collections)
oanim.ops.ed.redo()
assert fresh(arm_l).collections == ["Limbs"]
# A name taken gets a number; the same name, an empty one or a collection not there changes nothing.
for blank in (" ", "", "\t "):
    assert oanim.ops.layer.collection_rename(collection="Limbs", name=blank) == {'CANCELLED'}, repr(blank)
assert oanim.ops.layer.collection_rename(collection="Limbs", name="Torso") == {'FINISHED'}
assert fresh(arm_l).collections == ["Torso.001"], fresh(arm_l).collections
assert fresh(body).collections == ["Torso"]
for c, n in (("Torso", "Torso"), ("Torso", ""), ("Nope", "X")):
    assert oanim.ops.layer.collection_rename(collection=c, name=n) == {'CANCELLED'}, (c, n)

# --- Select Its Members: its layers picked (the first active), its bones selected, the rest let go.
layers.active = fresh(body)
assert oanim.ops.layer.collection_select(collection="Torso.001") == {'FINISHED'}
assert layers.active.id in (arm_l.id, arm_r.id), layers.active.name
picked = {l.name for l in layers.all() if l.select or l.id == layers.active.id}
assert picked == {"Arm_L", "Arm_R"}, picked
sel = {b["name"] for b in fresh(rig).bones if b["selected"]}
assert sel == {"arm"}, sel
# Again for the other one: what was picked is let go.
assert oanim.ops.layer.collection_select(collection="Torso") == {'FINISHED'}
assert layers.active.id == body.id
assert {l.name for l in layers.all() if l.select or l.id == layers.active.id} == {"Body"}
assert not any(b["selected"] for b in fresh(rig).bones), "the arm bone let go"
assert oanim.ops.layer.collection_select(collection="Nope") == {'CANCELLED'}
print("collection_list OK")
