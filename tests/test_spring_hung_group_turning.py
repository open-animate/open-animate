"""A spring in a bone group hung from a bone of the bone layer around it, the group turning by its own Rotation keys: a frame shows the same
whichever frames were looked at before, with a bone that doesn't inherit its parent's turn, and with a hand pinned to the scene.

Run with:  OpenAnimate --background --python tests/test_spring_hung_group_turning.py
"""
import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}


def bone(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent=parent) == DONE


def scene(pinned, influence):
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.frame_current = True, 0
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Body"
    bone("clav", (.2, 0), (.6, .1))
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Arm"
    if layers["Arm"].id not in [c.id for c in layers["Body"].children]:
        assert ops.layer.move_to_group(group=str(layers["Body"].id)) == DONE
    layers.active = layers["Arm"]
    bone("Up", (.6, .1), (1.1, .3))
    bone("Fore", (1.1, .3), (1.6, .05), "Up")
    bone("Hand", (1.6, .05), (2, .2), "Fore")
    bone("Band", (1, .5), (1.4, .8), "Up")
    assert ops.armature.bone_parent_set(bone="Up", parent="clav", parent_layer=str(layers["Body"].id)) == DONE
    layers.active = layers["Arm"]
    if pinned:
        assert ops.armature.ik_end_add(bone="Fore") == DONE
        assert ops.armature.ik_pin_set(bone="Fore", type="IK_END", to="SCENE") == DONE
    else:
        assert ops.armature.bone_relations_set(bone="Fore", inherit_rotation="0") == DONE
    spring = "Band" if pinned else "Hand"
    assert ops.armature.constraint_add(bone=spring, type="DYNAMICS") == DONE
    # (A number of its own each time: no simulation kept from the scene before is used.)
    layers["Arm"].bone_constraint_set(spring, 0, influence=influence)
    for f, turn in ((5, 20), (11, -15)):
        doc.frame_current = f
        layers["Arm"].rotation = turn
    if pinned:
        for f, turn in ((4, .6), (9, -.1)):
            doc.frame_current = f
            layers["Body"].bone_set("clav", angle=turn)
    doc.frame_current = 0
    return spring


for pinned in (False, True):
    seen = []
    for n, order in enumerate(((7,), (15, 11, 7), (5, 6, 7), (1, 2, 3, 4, 5, 6, 7), (3, 7))):
        spring = scene(pinned, 1 - 1e-5 * (n + 1))
        for f in order:
            doc.frame_current = f
        tail = next(b for b in layers["Arm"].bones if b["name"] == spring)["tail"][:2]
        seen.append(layers["Arm"].to_document(tail))
    apart = max(math.dist(p, q) for p in seen for q in seen)
    assert apart < 2e-3, (pinned, apart, seen)

print("spring hung group turning: ok")
