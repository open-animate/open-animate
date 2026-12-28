"""Bones that hang from a bone of another bone layer, copied and pasted on frame 0: the copies rest where the bones do. They
kept the place they had from that bone, measured from the bone layer, and landed elsewhere; in a bone layer turned over or of
another size, turned over or of that size.

Run with:  OpenAnimate --background --python tests/test_bone_copy_hung.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}


def bone(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent=parent) == FIN
    ops.armature.select_none()


for hung, size in ((False, (1, 1)), (True, (1, 1)), (True, (1, -1)), (True, (1.4, 1.4)), (True, (-1.4, 1.4))):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    for name in ("Body", "Arm"):
        if name == "Body":
            ops.layer.select_none()
        else:
            layers.active = layers["Body"]
        assert ops.layer.new_bone() == FIN
        layers.active.name = name
    if layers["Arm"].parent is None:
        layers.active = layers["Arm"]
        assert ops.layer.move_to_group(group=str(layers["Body"].id)) == FIN
    layers["Arm"].scale_x, layers["Arm"].scale_y = size
    layers.active = layers["Body"]
    bone("Chest", (0, 0), (.1, .6))
    layers.active = layers["Arm"]
    bone("Up", (.6, .1), (1.1, .3))
    bone("Lo", (1.1, .3), (1.5, .2), "Up")
    if hung:
        assert ops.armature.bone_parent_set(bone="Up", parent="Chest", parent_layer=str(layers["Body"].id)) == FIN
    ops.armature.select_none()
    layers["Arm"].select_bone("Up")
    layers["Arm"].select_bone("Lo", extend=True)
    assert ops.armature.copy() == FIN and ops.armature.paste() == FIN
    doc.frame_current = 5
    doc.frame_current = 0
    ends = {b["name"]: (*b["head"], *b["tail"]) for b in layers["Arm"].bones}
    assert len(ends) == 4, ends
    copies = [n for n in ends if n not in ("Up", "Lo")]
    for was, now in zip(("Up", "Lo"), copies):
        assert math.dist(ends[was], ends[now]) < 1e-3, (hung, size, was, ends)

# A bone copied without its parent, which is of another size there: it hangs from it again, where it was, with what hangs from it.
for size in ((1, 1), (1, -1), (1.5, 1.5)):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Arm"
    bone("Up", (.6, .1), (1.1, .3))
    layers["Arm"].bone_set("Up", scale=size)
    bone("Lo", (1.1, .3), (1.5, .2), "Up")
    bone("Hand", (1.5, .2), (1.7, .4), "Lo")
    layers["Arm"].select_bone("Lo")
    layers["Arm"].select_bone("Hand", extend=True)
    assert ops.armature.copy() == FIN and ops.armature.paste() == FIN
    doc.frame_current = 5
    doc.frame_current = 0
    ends = {b["name"]: (*b["head"], *b["tail"]) for b in layers["Arm"].bones}
    copies = [n for n in ends if n not in ("Up", "Lo", "Hand")]
    assert len(copies) == 2, ends
    for was, now in zip(("Lo", "Hand"), copies):
        assert math.dist(ends[was], ends[now]) < 1e-3, (size, was, ends)

print("test_bone_copy_hung: all passed")
