"""Layer Symmetrize of a bone group sized unevenly, its first bone hung from a bone of the bone layer around it: the copy's bones rest as
the mirror image, as they do sized evenly or not hung, and move and turn so where the first is keyed, the group flipped too; symmetrized again keeping the
partner's animation, the other arm stays as it was.

Run with:  OpenAnimate --background --python tests/test_symmetrize_uneven_hung.py
"""
import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}


def bone(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent=parent) == DONE


def ends(name):
    layer = layers[name]
    return {b["name"]: [layer.to_document(b[e][:2]) for e in ("head", "tail")] for b in layer.bones}


def moving(name):
    """Where the first bone's head and the second's tail are on each keyed frame, and at rest."""
    out = []
    for frame in (0, 5, 10):
        doc.frame_current = frame
        now = ends(name)
        out += [now[next(n for n in now if n.startswith("Up"))][0], now[next(n for n in now if n.startswith("Fore"))][1]]
    doc.frame_current = 0
    return out


for size, hung in (((1.3, 1.3), True), ((1.3, 1), False), ((1.3, 1), True), ((1, .7), True), ((-1, 1), True), ((1, -1.2), True),
                   ((-1, 1), False), ((-1, -1), True)):
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current = 0
    assert ops.layer.new_bone() == DONE
    body = layers.active
    body.name = "Body"
    bone("hips", (0, -.6), (0, 0))
    bone("clav_L", (.2, 0), (.6, .1), "hips")
    bone("clav_R", (-.2, 0), (-.6, .1), "hips")
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Arm_L"
    if layers["Arm_L"].id not in [c.id for c in layers["Body"].children]:
        assert ops.layer.move_to_group(group=str(layers["Body"].id)) == DONE
    layers["Arm_L"].scale_x, layers["Arm_L"].scale_y = size
    layers.active = layers["Arm_L"]
    bone("Up", (.6, .1), (1.1, .3))
    bone("Fore", (1.1, .3), (1.6, .05), "Up")
    if hung:
        assert ops.armature.bone_parent_set(bone="Up", parent="clav_L", parent_layer=str(layers["Body"].id)) == DONE
    layers["Arm_L"].rotation = 20
    at, way = next((b["position"], b["angle"]) for b in layers["Arm_L"].bones if b["name"] == "Up")
    for frame, x, y in ((5, .2, .1), (10, -.1, .3)):
        doc.frame_current = frame
        layers["Arm_L"].bone_set("Up", position=(at[0] + x, at[1] + y), angle=way + 3 * x)
        doc.frame_current = frame + 1
    doc.frame_current = 0
    ops.layer.select_none()
    layers.active = layers["Arm_L"]
    assert ops.layer.symmetrize() == DONE
    left, right = ends("Arm_L"), ends("Arm_R")
    off = max(math.dist((-x, y), q) for n in left for (x, y), q in zip(left[n], right[n]))
    assert off < 1e-4, (size, hung, off)
    left, right = moving("Arm_L"), moving("Arm_R")
    off = max(math.dist((-x, y), q) for (x, y), q in zip(left, right))
    assert off < 1e-3, ("keyed", size, hung, off)
    # (Posed its own way since.)
    doc.frame_current = 5
    up = next(b for b in layers["Arm_R"].bones if b["name"].startswith("Up"))
    layers["Arm_R"].bone_set(up["name"], angle=up["angle"] + .5)
    doc.frame_current = 0
    right = moving("Arm_R")
    ops.layer.select_none()
    layers.active = layers["Arm_L"]
    assert ops.layer.symmetrize(animation="KEEP_PARTNER") == DONE
    off = max(math.dist(p, q) for p, q in zip(right, moving("Arm_R")))
    assert off < 1e-4, ("again, keeping the partner's", size, hung, off)

print("symmetrize uneven hung: ok")
