"""Symmetrize on a 2 Axis Controller whose side plays an action: the other side's knob goes across the middle, as a plain bone
beside it does. It was put on the knob it was made from.

Run with:  OpenAnimate --background --python tests/test_symmetrize_knob.py
"""

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
A = ops.armature
DONE = {'FINISHED'}

for there in (False, True):
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.auto_key = True
    ops.layer.new_bone()
    rig = layers.active
    bones = [("Arm_L", 1.0), ("Knob_L", 2.5)] + ([("Knob_R", -1.0)] if there else [])
    for name, x in bones:
        A.select_none()
        assert A.bone_add(name=name, head_x=str(x), head_y="1", tail_x=str(x + .3), tail_y="1", parent="") == DONE
        if name.startswith("Knob"):
            assert A.bone_convert(type="CONTROLLER_2D") == DONE
    A.select_none()
    rig.select_bone("Knob_L")
    assert A.controller_action_new(side="RIGHT") == DONE
    doc.frame_current = 10
    rig.bone_set("Arm_L", angle=1.0)
    doc.frame_current = 9
    assert ops.anim.action_set(name="") == DONE
    doc.frame_current = 0
    A.select_none()
    rig.select_bone("Arm_L")
    rig.select_bone("Knob_L", extend=True)
    assert A.symmetrize() == DONE
    for _ in range(2):
        head = {b["name"]: tuple(round(c, 3) for c in b["head"]) for b in rig.bones}
        assert head == {"Arm_L": (1, 1), "Knob_L": (2.5, 1), "Arm_R": (-1, 1), "Knob_R": (-2.5, 1)}, (there, head)
        doc.frame_current = 3
        doc.frame_current = 0

print("test_symmetrize_knob: all passed")
