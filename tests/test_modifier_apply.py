"""Applying and duplicating modifiers, as the header menu and Ctrl A / Shift D over a modifier do:
Apply makes it part of the drawing (on Setup, frame 0), Duplicate copies it below itself
("Resample.001"). The Armature modifier can't be applied or copied. The Mirror modifier
is gone (2026-12-07): it can't be added, and an older file's opens without it.

Run with:  OpenAnimate --background --python tests/test_modifier_apply.py
"""

import json
import os
import tempfile
import zipfile

import oanim

layers = oanim.data.layers
doc = oanim.data.document
doc.frame_current = 0

art = layers.active
art.add_curve([(0.2, 0.0), (0.6, 0.3), (0.9, -0.2)])
assert oanim.ops.object.modifier_add(type="RESAMPLE") == {'FINISHED'}
assert [m["type"] for m in art.modifiers] == ["RESAMPLE"]

# Duplicate: below itself, the next free number.
assert oanim.ops.object.modifier_duplicate(index="0") == {'FINISHED'}
assert [m["name"] for m in art.modifiers] == ["Resample", "Resample.001"], art.modifiers
assert oanim.ops.object.modifier_duplicate(index="1") == {'FINISHED'}
assert [m["name"] for m in art.modifiers] == ["Resample", "Resample.001", "Resample.002"], art.modifiers
oanim.ops.object.modifier_remove(index="2")
oanim.ops.object.modifier_remove(index="1")

# Apply: only on Setup.
doc.frame_current = 5
assert oanim.ops.object.modifier_apply(index="0") == {'CANCELLED'}
doc.frame_current = 0
shown = len(art.evaluated()[0])
assert art.point_count == 3 and shown > 3
assert oanim.ops.object.modifier_apply(index="0") == {'FINISHED'}
assert art.modifiers == [] and art.point_count == shown, "the points it added are the drawing's own now"
assert len(art.evaluated()[0]) == shown, "and it looks as it did"
assert oanim.wm.undo_history()[0][-1] == "Apply Resample"
oanim.ops.ed.undo()
assert [m["type"] for m in art.modifiers] == ["RESAMPLE"] and art.point_count == 3

# No Mirror modifier: it can't be added, and an older file's is left out as it opens (the others kept, in order).
assert oanim.ops.object.modifier_add(type="MIRROR") == {'CANCELLED'}
assert [m["type"] for m in art.modifiers] == ["RESAMPLE"]
folder = tempfile.mkdtemp(prefix="oanim_no_mirror_")
saved = os.path.join(folder, "now.oanim")
assert oanim.ops.wm.save_as_mainfile(filepath=saved) == {'FINISHED'}
old = os.path.join(folder, "old.oanim")
mirror = {"type": "MIRROR", "name": "Mirror", "axis_x": True, "axis_y": False, "center": [0, 0], "merge": True,
          "merge_distance": 0.002, "mirror_bones": True}
put = 0


def with_mirror(node):
    """Puts the old Mirror modifier above every modifier stack in the file's JSON."""
    global put
    if isinstance(node, dict):
        if isinstance(node.get("modifiers"), list) and node["modifiers"]:
            node["modifiers"].insert(0, dict(mirror))
            put += 1
        for v in node.values():
            with_mirror(v)
    elif isinstance(node, list):
        for v in node:
            with_mirror(v)


with zipfile.ZipFile(saved) as src, zipfile.ZipFile(old, "w") as dst:
    for item in src.infolist():
        data = src.read(item.filename)
        if item.filename.endswith(".json"):
            j = json.loads(data)
            with_mirror(j)
            data = json.dumps(j).encode()
        dst.writestr(item, data)
assert put == 1, put
assert oanim.ops.wm.open_mainfile(filepath=old, confirmed="1") == {'FINISHED'}
art = next(l for l in layers.all() if l.name == art.name)
assert [m["type"] for m in art.modifiers] == ["RESAMPLE"], art.modifiers
assert art.point_count == 3 and len(art.evaluated()[0]) == shown, "drawn as before, unmirrored"
layers.active = art

# The Armature modifier can't be applied or duplicated.
assert oanim.ops.layer.new_bone() == {'FINISHED'}
rig = layers.active
oanim.ops.armature.bone_add(name="arm", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
layers.active = art
assert oanim.ops.layer.move_to_group(group=str(rig.id)) == {'FINISHED'}
art = next(l for l in layers.all() if l.id == art.id)
layers.active = art
assert oanim.ops.object.modifier_add(type="ARMATURE") == {'FINISHED'}
k = next(i for i, m in enumerate(art.modifiers) if m["type"] == "ARMATURE")
assert oanim.ops.object.modifier_apply(index=str(k)) == {'CANCELLED'}
assert oanim.ops.object.modifier_duplicate(index=str(k)) == {'CANCELLED'}
assert sum(m["type"] == "ARMATURE" for m in art.modifiers) == 1

# A target drawing its own line along what it gives (Use Parent Line off) loses it to the layer's, which is said, in the
# words an applied sub shape has; not where the target has no line, or follows the parent's. Where the layer has none to
# give the target keeps its own in its layer, no longer along the edge in front: said too.
for own, target_line, layer_line in ((True, True, True), (False, True, True), (True, False, True), (True, True, False)):
    assert oanim.ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
    layers = oanim.data.layers
    base = layers.active
    base.name = "Base"
    base.add_primitive("BOX", [(-0.6, -0.5), (0.2, 0.3)], fill=True)
    base.set_shape_style(0, has_outline=layer_line)
    oanim.ops.layer.new()
    cutter = layers.active
    cutter.name = "Cutter"
    cutter.add_primitive("BOX", [(-0.2, -0.1), (0.6, 0.7)], fill=True)
    cutter.set_shape_style(0, has_outline=target_line)
    layers.active = base
    assert oanim.ops.object.modifier_add(type="BOOLEAN", targets="Cutter", operation="SUBTRACT",
                                         use_parent_line="0" if own else "1") == {'FINISHED'}
    said = oanim.wm.banner_report()[0]
    assert oanim.ops.object.modifier_apply(index="0") == {'FINISHED'}
    told = oanim.wm.banner_report()
    went = "Applied: Cutter's own line went, the edges take the parent's line"
    assert (told[0] != said and told[3] == went) == (own and target_line and layer_line), (own, target_line, layer_line, told)
    stays = "Applied: Cutter's own line stays in its layer: where that is below, the fill covers part of it"
    assert (told[0] != said and told[3] == stays) == (not layer_line), (own, target_line, layer_line, told)

print("modifier_apply: ok")
