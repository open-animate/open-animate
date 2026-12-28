"""A bone hung from a 2 Axis Controller in a bone layer around its own follows the controller's knob, as one in the controller's own
bone layer does: where the knob goes, and how it is turned. With Follow Knob off, it rides the box.

Run with:  OpenAnimate --background --python tests/test_bone_hung_from_knob.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}


def bone(layer, name):
    return next(b for b in layer.bones if b["name"] == name)


def scene(inside, flipped=False, spring=False):
    """K, a controller, turned and its knob moved on frame 8; "Arm" and "Hand" hang from it, in its own bone layer or in one inside."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Body"
    body = layers["Body"].id
    assert ops.armature.bone_add(name="K", head_x="1", head_y="1", tail_x="1.4", tail_y="1.1") == FIN
    assert ops.armature.bone_convert(type="CONTROLLER_2D") == FIN
    assert ops.armature.controller_action_new(side="RIGHT") == FIN
    assert ops.anim.action_set(name="") == FIN
    doc.frame_current = 0
    home = "Body"
    if inside:
        layers.active = layers["Body"]
        assert ops.layer.new_bone() == FIN
        home = layers.active.name = "In"
        if layers["In"].parent is None or layers["In"].parent.id != body:
            assert ops.layer.move_to_group(group=str(body)) == FIN
        if flipped:
            layers["In"].scale_x = -1
    layers.active = layers[home]
    side = -1 if inside and flipped else 1
    for name, a, b, parent in (("Arm", (1, 1), (1.8, 1.3), "" if inside else "K"), ("Hand", (1.8, 1.3), (2.2, 1.3), "Arm")):
        assert ops.armature.bone_add(name=name, head_x=str(side * a[0]), head_y=str(a[1]), tail_x=str(side * b[0]), tail_y=str(b[1]),
                                     parent=parent) == FIN
    if inside:
        layers["In"].select_bone("Arm")
        assert ops.armature.bone_parent_set(bone="Arm", parent="K", parent_layer=str(body)) == FIN
    if spring:
        assert ops.armature.constraint_add(type="DYNAMICS", bone="Hand") == FIN
    layers.active = layers["Body"]
    doc.frame_current = 8
    layers["Body"].bone_set("K", angle=bone(layers["Body"], "K")["angle"] + .7, knob=(9, 3))
    doc.frame_current = 0
    return layers[home]


def places(layer):
    out = []
    mirrored = -1 if layer.scale_x < 0 else 1
    for f in (4, 8, 10, 14):
        doc.frame_current = 0
        doc.frame_current = f
        for name in ("Arm", "Hand"):
            b = bone(layers[layer.name], name)
            out += [(mirrored * x, y) for x, y in (b["head"], b["tail"])]
    return out


def off(a, b):
    return max(math.dist(p, q) for p, q in zip(a, b))


for spring in (False, True):
    want = places(scene(False, spring=spring))
    assert off(want[:4], want[4:8]) > .2, want
    for flipped in (False, True):
        shown = places(scene(True, flipped, spring))
        assert off(want, shown) < (.02 if spring else 1e-3), (spring, flipped, off(want, shown), want, shown)

# --- Follow Knob off: it rides the box, which stays
layer = scene(True)
rest = [bone(layer, "Arm")[k] for k in ("head", "tail")]
layers.active = layers["In"]
assert ops.armature.bone_relations_set(bone="Arm", follow_knob="0") == FIN
doc.frame_current = 8
assert off(rest, [bone(layers["In"], "Arm")[k] for k in ("head", "tail")]) < 1e-4, "the box doesn't move"

# --- and it stays off in a copy made by Symmetrize, with the controller moved to another bone group, and where the bone it hangs
# from is deleted what hung from that goes to the outer bone it hung from, as in one bone layer
def inner(name, parent, bones):
    ops.layer.select_none()
    if parent:
        layers.active = layers[parent]
    assert ops.layer.new_bone() == FIN
    made = layers.active
    made.name = name
    if parent and (made.parent is None or made.parent.name != parent):
        assert ops.layer.move_to_group(group=str(layers[parent].id)) == FIN
    layers.active = layers[name]
    for n, a, b, up in bones:
        assert ops.armature.bone_add(name=n, head_x=str(a[0]), head_y=str(a[1]), tail_x=str(b[0]), tail_y=str(b[1]), parent=up) == FIN


def hang(layer, name, to, parent):
    layers.active = layers[layer]
    layers[layer].select_bone(name)
    assert ops.armature.bone_parent_set(bone=name, parent=parent, parent_layer=str(layers[to].id)) == FIN


for change in ("symmetrize", "move the controller"):
    for follows in (True, False):
        assert ops.wm.read_homefile(confirmed="1") == FIN
        doc.auto_key, doc.frame_current = True, 0
        inner("Body_L", None, [("Root", (0, 0), (0, 1), ""), ("K", (1, 1), (1.4, 1.1), "")])
        layers["Body_L"].select_bone("K")
        assert ops.armature.bone_convert(type="CONTROLLER_2D") == FIN
        inner("Mid", "Body_L", [])
        inner("Arm_L", "Mid", [("C", (1, 1), (1.8, 1.3), "")])
        hang("Arm_L", "C", "Body_L", "K")
        layers.active = layers["Arm_L"]
        if not follows:
            assert ops.armature.bone_relations_set(bone="C", follow_knob="0") == FIN
        layers.active = layers["Body_L"]
        doc.frame_current = 8
        layers["Body_L"].bone_set("K", knob=(9, 0), angle=bone(layers["Body_L"], "K")["angle"] + .7)
        doc.frame_current = 9
        doc.frame_current = 8
        was = layers["Arm_L"].to_document(bone(layers["Arm_L"], "C")["tail"])
        assert (math.dist(was, (1.8, 1.3)) > .1) == follows, (change, follows, was)
        doc.frame_current = 0
        ops.layer.select_none()
        layers.active = layers["Body_L"]
        copy = "Arm_L"
        if change == "symmetrize":
            assert ops.layer.symmetrize() == FIN
            copy, was = "Arm_R", (-was[0], was[1])
        else:
            ops.armature.select_none()
            layers["Body_L"].select_bone("K")
            assert ops.armature.move_to_group(target=str(layers["Mid"].id)) == FIN
        assert bone(layers[copy], "C")["follow_knob"] == follows, (change, follows)
        doc.frame_current = 8
        now = layers[copy].to_document(bone(layers[copy], "C")["tail"])
        assert math.dist(was, now) < 1e-3, (change, follows, was, now)

turned = []
for inside in (False, True):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key, doc.frame_current = True, 0
    inner("Body", None, [("Chest", (0, 0), (0, 1), "")])
    home = "Body"
    if inside:
        home = "Arm"
        inner("Arm", "Body", [])
    layers.active = layers[home]
    for n, a, b, up in (("Up", (.2, 1), (1, 1), "" if inside else "Chest"), ("Lo", (1, 1), (1.8, 1), "Up")):
        assert ops.armature.bone_add(name=n, head_x=str(a[0]), head_y=str(a[1]), tail_x=str(b[0]), tail_y=str(b[1]), parent=up) == FIN
    if inside:
        hang("Arm", "Up", "Body", "Chest")
    doc.frame_current = 8
    layers["Body"].bone_set("Chest", angle=bone(layers["Body"], "Chest")["angle"] + .6)
    doc.frame_current = 0
    layers.active = layers[home]
    ops.armature.select_none()
    layers[home].select_bone("Up")
    assert ops.armature.bone_delete() == FIN
    doc.frame_current = 8
    turned.append(bone(layers[home], "Lo")["tail"])
assert math.dist(turned[0], (1.8, 1)) > .3 and math.dist(*turned) < 1e-3, turned

# --- Off the knob with its parent (Follow Knob off), and that parent deleted or moved elsewhere alone: handed to the controller, it
# still rides the box
for inside, how in ((False, "delete"), (True, "delete"), (True, "move")):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key, doc.frame_current = True, 0
    inner("Body", None, [("K", (1, 1), (1.4, 1.1), "")])
    layers["Body"].select_bone("K")
    assert ops.armature.bone_convert(type="CONTROLLER_2D") == FIN
    assert ops.armature.controller_action_new(side="RIGHT") == FIN
    assert ops.anim.action_set(name="") == FIN
    doc.frame_current = 0
    home = "Body"
    if inside:
        home = "Arm"
        inner("Arm", "Body", [])
    layers.active = layers[home]
    for n, a, b, up in (("Up", (1, 1), (1.8, 1.3), "" if inside else "K"), ("Lo", (1.8, 1.3), (2.4, 1.3), "Up")):
        assert ops.armature.bone_add(name=n, head_x=str(a[0]), head_y=str(a[1]), tail_x=str(b[0]), tail_y=str(b[1]), parent=up) == FIN
    if inside:
        hang("Arm", "Up", "Body", "K")
    layers.active = layers[home]
    assert ops.armature.bone_relations_set(bone="Up", follow_knob="0") == FIN
    doc.frame_current = 8
    layers["Body"].bone_set("K", knob=(9, 3))
    doc.frame_current = 0
    layers.active = layers[home]
    ops.armature.select_none()
    layers[home].select_bone("Up")
    if how == "delete":
        assert ops.armature.bone_delete() == FIN
    else:
        assert ops.armature.move_to_group(target=str(layers["Body"].id), selected_only="1") == FIN
    doc.frame_current = 8
    lo = bone(layers[home], "Lo")
    assert not lo["follow_knob"] and math.dist(lo["tail"], (2.4, 1.3)) < 1e-3, (inside, how, lo["follow_knob"], lo["tail"])

# --- The outer bone it hangs from deleted: handed to that bone's parent, as in one bone layer, not let go of
turned = []
for inside in (False, True):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key, doc.frame_current = True, 0
    inner("Body", None, [("Chest", (0, 0), (0, 1), ""), ("Up", (0, 1), (.5, 1), "Chest")])
    home = "Body"
    if inside:
        home = "Arm"
        inner("Arm", "Body", [])
    layers.active = layers[home]
    assert ops.armature.bone_add(name="Lo", head_x=".5", head_y="1", tail_x="1", tail_y="1", parent="" if inside else "Up") == FIN
    if inside:
        hang("Arm", "Lo", "Body", "Up")
    doc.frame_current = 8
    layers["Body"].bone_set("Chest", angle=bone(layers["Body"], "Chest")["angle"] + .6)
    doc.frame_current = 0
    layers.active = layers["Body"]
    ops.armature.select_none()
    layers["Body"].select_bone("Up")
    assert ops.armature.bone_delete() == FIN
    doc.frame_current = 8
    turned.append(bone(layers[home], "Lo")["tail"])
assert math.dist(turned[0], (1, 1)) > .3 and math.dist(*turned) < 1e-3, turned

print("test_bone_hung_from_knob: all passed")
