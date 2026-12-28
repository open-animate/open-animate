"""A bone's name may hold any letters, a closing quote and bracket too: a driver reading or on such a bone goes on working
after the bone is renamed to it, and in the file opened again, and its keys are found.

Run with:  OpenAnimate --background --python tests/test_bone_name_brackets.py
"""

import json
import os
import tempfile

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}
path = os.path.join(tempfile.mkdtemp(prefix="oanim_bone_name_brackets_"), "rig.oanim")

for name in ('a"b', 'a]b', 'a[b', 'a\\b', 'a"]b', '"]', 'a"].angle'):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    for bone, x in (("Knob", 0), ("Arm", 2)):
        assert ops.armature.bone_add(name=bone, head_x=str(x), head_y="0", tail_x=str(x + 1), tail_y="0", parent="") == FIN
    rig = layers["Rig"]
    source = [{"name": "k", "layer": rig.id, "path": 'bones["Knob"].angle', "component": -1}]
    assert ops.anim.driver_add(layer=str(rig.id), path='bones["Arm"].angle', expression="k", vars=json.dumps(source)) == FIN
    doc.frame_current = 10
    rig.bone_set("Knob", angle=.8)

    def turns():
        doc.frame_current = 10
        return {b["name"]: round(b["angle"], 3) for b in layers["Rig"].bones}

    assert turns() == {"Knob": .8, "Arm": .8}, turns()
    doc.frame_current = 0
    layers["Rig"].bone_set("Knob", name=name)
    assert turns() == {name: .8, "Arm": .8}, (name, turns())
    # The driven one too.
    doc.frame_current = 0
    other = name + "2"
    layers["Rig"].bone_set("Arm", name=other)
    assert turns() == {name: .8, other: .8}, (name, turns())
    assert layers["Rig"].keyframes('bones["%s"].angle' % name), name
    assert ops.wm.save_copy(filepath=path) == FIN and ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN
    assert turns() == {name: .8, other: .8}, (name, "opened again", turns())

print("test_bone_name_brackets: all passed")
