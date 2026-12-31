"""The Armature modifier lets bones move a layer: without one they don't. It is added in Add Modifier (inside a bone group
only, one each), or by itself when the layer is given weights or a Parent Bone; a group's, with a bone, moves everything
inside and sets the layers' own aside; taking it off keeps the weights; a layer dragged out of its bone group keeps it for
when it goes back.

Run with:  OpenAnimate --background --python tests/test_armature_card.py
"""

import json
import math
import os
import tempfile
import zipfile

import oanim

ops = oanim.ops
layers = oanim.data.layers
FIN, NO = {'FINISHED'}, {'CANCELLED'}


def find(name):
    return next(l for l in layers.all() if l.name == name)


def pick(name):
    layers.active = find(name)
    return find(name)


def armature(name):
    return next((m for m in find(name).modifiers if m["type"] == "ARMATURE"), None)


def index(name):
    return next(i for i, m in enumerate(find(name).modifiers) if m["type"] == "ARMATURE")


def fresh():
    """A bone group "Rig" (Arm, turned by 1 on frame 10, and Leg above it), a drawing "Art" in it and "Out" outside."""
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.auto_freeze_keys = False
    doc.auto_key = True
    doc.frame_current = 0
    ops.layer.new()
    layers.active.name = "Out"
    layers.active.add_curve([(0.2, 0.0), (0.6, 0.0)])
    ops.layer.new_bone()
    layers.active.name = "Rig"
    rig = find("Rig")
    assert ops.armature.bone_add(name="Arm", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="") == FIN
    assert ops.armature.bone_add(name="Leg", head_x="0", head_y="3", tail_x="1", tail_y="3", parent="") == FIN
    doc.frame_current = 10
    rig.bone_set("Arm", angle=1.0)
    doc.frame_current = 0
    draw("Art", rig)
    return doc


def draw(name, group):
    ops.layer.new()
    layers.active.name = name
    layers.active.add_curve([(0.5, 0.0), (0.9, 0.0)])
    if group:
        into(name, group)
    return find(name)


def into(name, group):
    pick(name)
    assert ops.layer.move_to_group(group=str(group.id) if group else "0") == FIN
    return pick(name)


def moved(name):
    """How far frame 10 turns the layer's first point about the origin."""
    doc = oanim.data.document
    doc.frame_current = 10
    l = find(name)
    x, y = l.to_document(l.evaluated()[0][0])
    doc.frame_current = 0
    return math.atan2(y, x)


def turns(name):
    return abs(moved(name) - 1.0) < 1e-3


def still(name):
    return abs(moved(name)) < 1e-6


# --- In a bone group with no Armature: bones don't move it, and it can be added there only, once
fresh()
assert armature("Art") is None and still("Art")
pick("Out")
assert ops.object.modifier_add(type="ARMATURE") == NO, "only inside a bone group"
pick("Rig")
assert ops.object.modifier_add(type="ARMATURE") == NO, "not the bone group itself"
pick("Art")
assert ops.object.modifier_add(type="ARMATURE") == FIN
assert ops.object.modifier_add(type="ARMATURE") == NO, "one each"
m = armature("Art")
assert (m["follow"], m["set_aside_by"], m["in_bone_group"]) == ("BONE", "", True), m
assert m["bone"] in [b["name"] for b in find("Rig").bones], "a new one follows a bone to start with"
assert find("Art").parent_bone_deform == "CURVE"
# The active bone, where there is one; and a new one's settings, not those of the one taken off.
fresh()
find("Rig").select_bone("Arm")
pick("Art")
assert ops.object.modifier_add(type="ARMATURE") == FIN
assert armature("Art")["bone"] == "Arm" and turns("Art")
assert ops.layer.parent_bone_set(deform="LAYER") == FIN and find("Art").parent_bone_deform == "LAYER"
assert ops.object.modifier_remove(index=str(index("Art"))) == FIN
assert ops.object.modifier_add(type="ARMATURE") == FIN and find("Art").parent_bone_deform == "CURVE"

# --- Automatic Weights adds it, and one undo takes both back
fresh()
pick("Art")
assert ops.weight.automatic(points="ALL") == FIN
assert armature("Art") and all(find("Art").weights) and moved("Art") > 0.5
ops.ed.undo()
assert armature("Art") is None and not any(find("Art").weights)

# --- So do Assign and a point's weight; Remove doesn't
fresh()
art = pick("Art")
art.select_points([0, 1])
find("Rig").select_bone("Arm")
assert ops.weight.assign(weight="1") == FIN
assert armature("Art") and turns("Art")

# --- Taking it off: the weights are kept, it stays off through other work, and adding it back restores them
weights = find("Art").weights
pick("Art")
assert ops.object.modifier_remove(index=str(index("Art"))) == FIN
assert armature("Art") is None and still("Art") and find("Art").weights == weights
ops.layer.new()
assert armature("Art") is None, "not put back by the next operator"
path = os.path.join(tempfile.mkdtemp(), "off.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == FIN and ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN
assert armature("Art") is None and still("Art"), "nor by opening the file"
pick("Art")
assert ops.object.modifier_add(type="ARMATURE") == FIN and turns("Art")
assert armature("Art")["follow"] == "WEIGHTS", "its weights are what it goes by again"
# Nor does it stay off once a point is given a weight again.
assert ops.object.modifier_remove(index=str(index("Art"))) == FIN
art, rig = pick("Art"), find("Rig")
arm = next(b["id"] for b in rig.bones if b["name"] == "Arm")
assert ops.weight.point_set(layer=str(art.id), point="0", bone=str(arm), weight="0.5") == FIN
assert armature("Art") is not None, "a weight given to a point"

# --- Weighted points pasted into a drawing with none bring it with them
fresh()
pick("Art").select_points([0, 1])
find("Rig").select_bone("Arm")
assert ops.weight.assign(weight="1") == FIN
assert ops.mesh.copy() == FIN
draw("Blank", find("Rig"))
assert armature("Blank") is None
assert ops.mesh.paste() == FIN
assert any(find("Blank").weights) and armature("Blank") is not None, find("Blank").weights

# --- Its eye
find("Art").modifier_set(index("Art"), show_viewport=False)
assert still("Art")
find("Art").modifier_set(index("Art"), show_viewport=True)

# --- A Parent Bone adds it; None leaves it; its eye stops a bone that moves the layer whole
fresh()
pick("Art")
assert ops.layer.parent_bone_set(bone="Arm") == FIN
assert armature("Art")["follow"] == "BONE" and armature("Art")["bone"] == "Arm" and turns("Art")
for deform in ("LAYER", "CURVE"):
    assert ops.layer.parent_bone_set(deform=deform) in (FIN, NO)
    assert turns("Art"), deform
    find("Art").modifier_set(index("Art"), show_viewport=False)
    assert still("Art"), (deform, "its eye off")
    find("Art").modifier_set(index("Art"), show_viewport=True)
pick("Art")
assert ops.layer.parent_bone_set(bone="") == FIN
assert armature("Art")["follow"] == "WEIGHTS" and still("Art")

# --- Follow: Bone takes the bone it is weighted to most; Weights goes back to the weights
fresh()
art = pick("Art")
art.select_points([0, 1])
find("Rig").select_bone("Arm")
ops.weight.assign(weight="1")
find("Rig").select_bone("Leg")
pick("Art")
assert ops.layer.parent_bone_set(follow="BONE") == FIN
assert armature("Art")["bone"] == "Arm", armature("Art")
assert ops.layer.parent_bone_set(follow="BONE") == NO, "it does already"
assert ops.layer.parent_bone_set(follow="WEIGHTS") == FIN
assert armature("Art")["follow"] == "WEIGHTS" and turns("Art"), "the weights were kept"
assert ops.layer.parent_bone_set(follow="SIDEWAYS") == NO

# --- Taking it off a layer with a Parent Bone lets go of the bone
assert ops.layer.parent_bone_set(bone="Arm") == FIN
assert ops.object.modifier_remove(index=str(index("Art"))) == FIN
assert find("Art").parent_bone in ("", None) and armature("Art") is None and still("Art")

# --- A group's, with a bone: everything inside moves, its own Armature or none; without one, each its own
doc = fresh()
rig = find("Rig")
ops.layer.new_group()
layers.active.name = "Hand"
into("Hand", rig)
into("Art", find("Hand"))
draw("Own", find("Hand"))
pick("Own")
assert ops.layer.parent_bone_set(bone="Leg") == FIN
pick("Hand")
assert ops.object.modifier_add(type="ARMATURE") == FIN
assert armature("Hand")["follow"] == "BONE" and armature("Hand")["bone"] == "", armature("Hand")
assert still("Art") and still("Own"), "no bone picked: the group moves nothing"
for deform in ("LAYER", "CURVE"):
    pick("Hand")
    assert ops.layer.parent_bone_set(bone="Arm", deform=deform) == FIN
    assert turns("Art") and turns("Own"), deform
    assert armature("Own")["set_aside_by"] == "Hand" and armature("Art") is None
    find("Hand").modifier_set(index("Hand"), show_viewport=False)
    assert still("Art") and still("Own") and armature("Own")["set_aside_by"] == "", (deform, "its eye off")
    find("Hand").modifier_set(index("Hand"), show_viewport=True)
pick("Hand")
assert ops.object.modifier_remove(index=str(index("Hand"))) == FIN
assert still("Art") and armature("Hand") is None and armature("Own")["bone"] == "Leg"

# --- A text or a raster layer takes it too, following a bone, and none of the others
for kind in ("new_raster", "new_text"):
    doc = fresh()
    assert getattr(ops.layer, kind)() == FIN
    layers.active.name = "Flat"
    into("Flat", find("Rig"))
    assert armature("Flat") is None
    assert ops.object.modifier_add(type="ARMATURE") == FIN, kind
    assert armature("Flat")["follow"] == "BONE"
    assert ops.object.modifier_add(type="BEVEL") == NO and ops.object.modifier_add(type="CURVE_DEFORM") == NO, kind
    assert ops.layer.parent_bone_set(bone="Arm") == FIN
    for on, angle in ((True, 1.0), (False, 0.0)):
        find("Flat").modifier_set(index("Flat"), show_viewport=on)
        doc.frame_current = 10
        (ax, ay), (bx, by) = find("Flat").to_document((0.0, 0.0)), find("Flat").to_document((1.0, 0.0))
        doc.frame_current = 0
        assert abs(math.atan2(by - ay, bx - ax) - angle) < 1e-3, (kind, on)

# --- Dragged out of the bone group: it waits there with its weights and bone, and works again back inside
for bone in (False, True):
    fresh()
    art = pick("Art")
    if bone:
        assert ops.layer.parent_bone_set(bone="Arm") == FIN
    else:
        art.select_points([0, 1])
        find("Rig").select_bone("Arm")
        assert ops.weight.assign(weight="1") == FIN
    into("Art", None)
    assert armature("Art")["in_bone_group"] is False and still("Art")
    assert ops.object.modifier_remove(index="5") == NO
    path = os.path.join(tempfile.mkdtemp(), "out.oanim")
    assert ops.wm.save_as_mainfile(filepath=path) == FIN and ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN
    into("Art", find("Rig"))
    assert turns("Art") and armature("Art")["in_bone_group"], bone
    # Into another bone group: its bones of the same names.
    into("Art", None)
    ops.layer.new_bone()
    layers.active.name = "Other"
    ops.armature.bone_add(name="Arm", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
    into("Art", find("Other"))
    assert still("Art")
    oanim.data.document.frame_current = 10
    find("Other").bone_set("Arm", angle=1.0)
    oanim.data.document.frame_current = 0
    assert turns("Art"), ("the other group's Arm", bone)

# --- Resample goes above it, and where the bones work when a group above bends the drawing
fresh()
pick("Art")
assert ops.weight.automatic(points="ALL") == FIN and ops.object.modifier_add(type="BEVEL") == FIN
assert ops.object.modifier_add(type="RESAMPLE") == FIN
assert [m["type"] for m in find("Art").modifiers] == ["RESAMPLE", "ARMATURE", "BEVEL"]

# --- A bevel under the bones the group above gives: the same with the drawing's own Armature set aside or with none
fresh()
ops.layer.new_group()
layers.active.name = "Hand"
into("Hand", find("Rig"))
for name in ("Art", "Twin"):
    ops.layer.new()
    layers.active.name = name + "_corner"
    layers.active.add_curve([(0.5, 0.0), (0.9, 0.0), (0.9, 0.4)])
    into(name + "_corner", find("Hand"))
pick("Art_corner")
assert ops.object.modifier_add(type="BEVEL") == FIN
find("Art_corner").modifier_set(0, amount=0.1, limit="NONE")
pick("Twin_corner")
assert ops.object.modifier_add(type="ARMATURE") == FIN and ops.object.modifier_add(type="BEVEL") == FIN
find("Twin_corner").modifier_set(1, amount=0.1, limit="NONE")
pick("Hand")
assert ops.layer.parent_bone_set(bone="Arm", deform="POINTS") == FIN
oanim.data.document.frame_current = 10
# (Stretched one way, a bevel before the bones isn't the bevel after them.)
find("Rig").bone_set("Arm", scale=(1.0, 3.0))
a, b = find("Art_corner").evaluated()[0], find("Twin_corner").evaluated()[0]
assert len(a) == len(b) > 3 and max(math.dist(p, q) for p, q in zip(a, b)) < 1e-6, (a, b)

# --- A reference posed Same as Original moves with its original, whatever is done to its own; with Own Bones, by its own
fresh()
pick("Art")
assert ops.weight.automatic(points="ALL") == FIN
assert ops.layer.make_reference() == FIN
layers.active.name = "Copy"
if not layers.active.reference["match_original"]:
    assert ops.layer.reference_set(match_original="1") == FIN
assert moved("Art") > 0.5 and abs(moved("Copy") - moved("Art")) < 1e-5
pick("Copy")
if armature("Copy"):
    ops.object.modifier_remove(index=str(index("Copy")))
assert ops.object.modifier_add(type="ARMATURE") == NO, "its pose is its original's"
assert abs(moved("Copy") - moved("Art")) < 1e-5
pick("Copy")
assert ops.layer.break_reference() == FIN
assert armature("Copy") and abs(moved("Copy") - moved("Art")) < 1e-5, "broken, it keeps the pose"

# --- A file from before format 18: every layer in a bone group had an Armature, groups none. What did nothing goes, a
# group with a Parent Bone gets one, and drivers on the modifiers after it still name theirs
doc = fresh()
rig = find("Rig")
ops.layer.new_group()
layers.active.name = "Hand"
into("Hand", rig)
draw("Held", find("Hand"))
pick("Hand")
assert ops.object.modifier_add(type="CURVE_DEFORM") == FIN
assert ops.layer.parent_bone_set(bone="Arm") == FIN
draw("Whole", rig)
pick("Whole")
assert ops.layer.parent_bone_set(bone="Arm", deform="LAYER") == FIN
pick("Art")
assert ops.object.modifier_add(type="BEVEL") == FIN
assert ops.anim.driver_add(layer=str(find("Art").id), path="modifiers[0].amount", expression="0.05") == FIN
path = os.path.join(tempfile.mkdtemp(), "old.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == FIN
with zipfile.ZipFile(path) as z:
    parts = {n: z.read(n) for n in z.namelist()}
root = json.loads(parts["document.json"])
root["version"] = 17
ids = {}


def walk(node):
    """Each layer's dict, wherever the file keeps it."""
    if isinstance(node, dict):
        if "name" in node and "id" in node and node["name"] in ("Art", "Hand", "Held", "Whole"):
            ids[node["name"]] = node
        for v in node.values():
            walk(v)
    elif isinstance(node, list):
        for v in node:
            walk(v)


walk(root)
assert set(ids) == {"Art", "Hand", "Held", "Whole"}, sorted(ids)
card = next(m for m in ids["Hand"]["modifiers"] if m["type"] == "ARMATURE")
ids["Hand"]["modifiers"] = [m for m in ids["Hand"]["modifiers"] if m["type"] != "ARMATURE"]
ids["Art"]["modifiers"] = [dict(card)] + ids["Art"]["modifiers"]
ids["Held"]["modifiers"] = [dict(card)]
whole = next(m for m in ids["Whole"]["modifiers"] if m["type"] == "ARMATURE")
whole["show"] = False  # its eye off used to leave a bone moving the layer whole
text = json.dumps(root)
assert "modifiers[0].amount" in text
parts["document.json"] = text.replace("modifiers[0].amount", "modifiers[1].amount").encode()
with zipfile.ZipFile(path, "w") as z:
    for n, data in parts.items():
        z.writestr(n, data)
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN
assert [m["type"] for m in find("Art").modifiers] == ["BEVEL"], find("Art").modifiers
assert [d["target"]["path"] for d in oanim.data.drivers] == ["modifiers[0].amount"]
assert all(not d["error"] for d in oanim.data.drivers)
assert [m["type"] for m in find("Hand").modifiers] == ["ARMATURE", "CURVE_DEFORM"], find("Hand").modifiers
assert find("Held").modifiers == [] and turns("Held"), "the group moves it"
assert armature("Whole")["show"] and turns("Whole"), "still moved, its eye on"

print("armature card: ok")
