"""A pinned IK End between keys shows an edit to its chain as it is made, not only once it is keyed: dragging the IK
point (or turning a bone of the chain) on a frame between keys poses the arm as it goes. The rig:
an upper arm with an IK Base and a forearm connected to it with an IK End at its tip, pinned to the scene,
keyed on 0 and 40, edited on 20.

Run with:  OpenAnimate --background --python tests/test_ik_pin_live_edit.py
"""

import math

import oanim

ops = oanim.ops
doc, layers = oanim.data.document, oanim.data.layers
doc.auto_freeze_keys = False
doc.frame_current = 0
assert ops.layer.new_bone() == {'FINISHED'}
rig = layers.active


def bone(name):
    return next(b for b in rig.bones if b["name"] == name)


def tip():
    return tuple(bone("Fore")["tail"])


def close(a, b, eps=1e-4):
    return all(abs(x - y) < eps for x, y in zip(a, b))


assert ops.armature.bone_add(name="Arm", head_x="0", head_y="1", tail_x="0", tail_y="0.3", parent="") == {'FINISHED'}
ops.armature.select_none()
assert ops.armature.bone_add(name="Fore", head_x="0", head_y="0.3", tail_x="-0.2", tail_y="0.4", parent="Arm") == {'FINISHED'}
assert ops.armature.bone_relations_set(bone="Fore", connected="1") == {'FINISHED'}
ops.armature.select_none()
assert ops.armature.ik_base_add(bone="Arm") == {'FINISHED'}
assert ops.armature.ik_end_add(bone="Fore") == {'FINISHED'}
assert ops.armature.ik_pin_set(bone="Fore", to="SCENE") == {'FINISHED'}

doc.auto_key = True
doc.frame_current = 40
rig.bone_set("Arm", angle=bone("Arm")["angle"] - 0.3)
rig.bone_set("Fore", angle=bone("Fore")["angle"] - 1.2)
doc.frame_current = 20

# --- Pinned between the keys: the point goes straight from where 0 has it to where 40 has it --------------------------
held = tip()
doc.frame_current = 0
t0 = tip()
doc.frame_current = 40
t40 = tip()
doc.frame_current = 20
assert close(tip(), held)
assert abs((held[0] - t0[0]) * (t40[1] - t0[1]) - (held[1] - t0[1]) * (t40[0] - t0[0])) < 1e-4, \
    ("on the straight way between the keys' points", held, t0, t40)

# --- An edit to the chain on 20, not keyed yet (as mid-drag): shown as it is made --------------------------------------
rig.bone_set("Arm", angle=bone("Arm")["angle"] + 0.5)
live = tip()
assert math.dist(live, held) > 0.1, ("the edit shows before it is keyed", live, held)
# Keyed (a frame change records it): the same pose, now standing on its key.
doc.frame_current = 21
doc.frame_current = 20
assert 20 in [k["frame"] for k in rig.keyframes('bones["Arm"].angle')]
assert close(tip(), live), ("keyed as it was shown", tip(), live)

# --- Auto-key off: the edit shows on the frame, and a frame change lets it go (pinned again between the keys) --------
doc.auto_key = False
doc.frame_current = 30  # between the keys on 20 and 40
between = tip()
rig.bone_set("Fore", angle=bone("Fore")["angle"] + 0.4)
assert math.dist(tip(), between) > 0.05, ("shown while not keyed", tip(), between)
doc.frame_current = 31
doc.frame_current = 30
assert close(tip(), between), ("let go: pinned between the keys again", tip(), between)

print("IK pin live edit: ok")
