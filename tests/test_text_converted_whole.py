"""A text whose Parent Bone is set to Deform: Curve is moved whole by it, as a text has no points to bend. Converted to
vectors, or to letters or words, it goes on so and doesn't shift, which is said; set to Curve again, it bends.

Run with:  OpenAnimate --background --python tests/test_text_converted_whole.py
"""

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
FIN = {'FINISHED'}


def scene(deform):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0
    ops.layer.new_bone()
    rig = layers.active
    rig.name = "Rig"
    ops.armature.bone_add(name="Arm", head_x="-0.8", head_y="0", tail_x="0.8", tail_y="0")
    rig.select_bone("Arm")
    assert ops.armature.bendy_set(bendy="1") == FIN
    assert ops.layer.new_text(text="Hi you", size="0.3", x="-0.5", y="0.1") == FIN
    text = layers.active
    text.name = "Words"
    ops.layer.move_to_group(group=str(rig.id))
    layers.active = layers["Words"]
    assert ops.layer.parent_bone_set(bone="Arm", deform=deform) == FIN
    # The bone's curve bent, and the bone turned, on frame 10.
    doc.frame_current = 10
    rig = layers["Rig"]
    layers.active = rig
    rig.select_bone("Arm")
    assert ops.armature.rotate(angle="25") == FIN
    assert ops.armature.curve_handle_set(bone="Arm", end="HEAD", x="0.3", y="0.5") == FIN
    layers.active = layers["Words"]


def places(layer):
    """Every point as it shows on the canvas, a group's layers' together, sorted."""
    out = []
    for l in (layer.children if layer.type == "GROUP" else [layer]):
        out += [l.to_document(p[:2]) for p in l.evaluated()[0]]
    return sorted((round(x, 3), round(y, 3)) for x, y in out)


def far(a, b):
    return max(abs(p - q) for s, t in zip(a, b) for p, q in zip(s, t))


for split in ("NONE", "LETTERS", "WORDS"):
    scene("CURVE")
    was = places(layers["Words"])
    assert ops.text.convert_to_vectors(split=split) == FIN
    layer = layers["Words"]
    now = places(layer)
    assert len(now) == len(was) and far(was, now) < 2e-3, (split, "it shifted", far(was, now))
    assert "moved whole by its bone" in wm.banner_report()[3], wm.banner_report()
    doc.frame_current = 0
    assert ops.layer.parent_bone_set(bone="Arm", deform="CURVE") == FIN, (split, wm.banner_report())
    doc.frame_current = 10
    assert far(was, places(layers["Words"])) > 0.02, (split, "bends once asked to")
    ops.ed.undo()
    ops.ed.undo()
    doc.frame_current = 10
    assert layers["Words"].type == "TEXT" and far(was, places(layers["Words"])) < 1e-3

# Moved whole already: nothing to say.
scene("LAYER")
ops.text.convert_to_vectors()
assert "moved whole" not in wm.banner_report()[3], wm.banner_report()

# In a group that bends (its Deform: Curve) the letters bend with it from then on, as all that is in it does, which is said.
for deform in ("LAYER", "CURVE"):
    scene("LAYER")
    doc.frame_current = 0
    layers.active = layers["Words"]
    assert ops.layer.parent_bone_set(bone="") == FIN
    assert ops.layer.group() == FIN
    group = layers.active
    group.name = "Held"
    ops.layer.select_none()
    layers.active = layers["Held"]
    assert ops.layer.parent_bone_set(bone="Arm", deform=deform) == FIN
    doc.frame_current = 10
    layers.active = layers["Words"]
    was = places(layers["Words"])
    assert ops.text.convert_to_vectors() == FIN
    bends = far(was, places(layers["Words"])) > 0.02
    assert bends == (deform == "CURVE"), (deform, far(was, places(layers["Words"])))
    assert ('bend with "Held" now' in wm.banner_report()[3]) == bends, wm.banner_report()

print("text converted whole tests passed")
