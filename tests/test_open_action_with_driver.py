"""An action opened and closed on another frame than 0 changes nothing: in a rig with a driver, what its action bones and
fix actions added on that frame went into the drawings' and bones' setup, once more at every visit.

Run with:  OpenAnimate --background --python tests/test_open_action_with_driver.py
"""

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
A = ops.armature
DONE = {'FINISHED'}

ops.wm.read_homefile(confirmed="1")
doc.frame_current = 0
doc.auto_key = True
ops.layer.new_bone()
rig = layers.active
rig.name = "Rig"
for name, x in (("Arm", 0), ("Knob", 3), ("Ear", -4), ("Extra", 6)):
    A.select_none()
    assert A.bone_add(name=name, head_x=str(x), head_y="0", tail_x=str(x + 1), tail_y="0", parent="") == DONE
ops.layer.new()
art = layers.active
if art.parent is None:
    ops.layer.move_to_group(group=str(rig.id))
    art = layers.active
art.add_curve([(0, 1), (1, 1), (1, 2)], closed=True, fill=True)


def pick(name):
    layers.active = rig
    A.select_none()
    rig.select_bone(name)


pick("Knob")
assert A.bone_convert(type="CONTROLLER_2D") == DONE
for way, bone in (("RIGHT", "Arm"), ("UP", "Ear")):
    doc.frame_current = 0
    pick("Knob")
    assert A.controller_action_new(side=way) == DONE
    doc.frame_current = 10
    rig.bone_set(bone, angle=1.0)
    doc.frame_current = 9
    assert ops.anim.action_set(name="") == DONE
# A fix action that follows the knob, with a pose near its rest.
doc.frame_current = 6
rig.bone_set("Knob", knob=(4, 20))
doc.frame_current = 5
doc.frame_current = 6
layers.active = rig
assert A.bone_fix_new(bones="Knob") == DONE
doc.frame_current = 10
rig.bone_set("Knob", knob=(1, 1))
art.set_point(1, (2, 3))
doc.frame_current = 9
assert ops.anim.action_set(name="") == DONE
doc.frame_current = 0
assert ops.anim.driver_add(layer=str(rig.id), path='bones["Extra"].angle', component="-1", expression="0.3",
                           vars="[]") == DONE


def rest():
    doc.frame_current = 3
    doc.frame_current = 0
    return ([tuple(round(c, 4) for c in p[:2]) for p in art.points],
            [(b["name"], round(b["angle"], 4), tuple(round(c, 4) for c in b["head"])) for b in rig.bones])


was = rest()
for visit in range(3):
    doc.frame_current = 6
    layers.active = rig
    assert ops.anim.action_set(name=rig.bone_fixes[0]["name"], layer=str(rig.id)) == DONE
    assert ops.anim.action_set(name="") == DONE
    assert rest() == was, ("frame 0 as it was", visit, rest(), was)

print("test_open_action_with_driver: all passed")
