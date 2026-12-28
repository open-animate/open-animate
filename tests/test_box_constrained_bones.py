"""The Transform Bones box moves and turns bones that have constraints, and those hung from them, as they show: a hand with an
Independent Angle constraint moved keeps its angle, as G keeps it.

Run with:  OpenAnimate --background --python tests/test_box_constrained_bones.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
DONE = {"FINISHED"}


def bone(name, head, tail, parent=""):
    ops.armature.select_none()
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent=parent) == DONE


def scene(constraint, size=(1, 1), **settings):
    """An arm, hand and finger, the hand with a constraint, posed on frame 10."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current = 0
    ops.layer.select_none()
    assert ops.layer.new_bone() == DONE
    rig = layers.active
    rig.name = "Body"
    rig.scale_x, rig.scale_y = size
    bone("Arm", (0, 0), (1, 0))
    bone("Hand", (1, 0), (1.5, .1), "Arm")
    bone("Finger", (1.5, .1), (1.8, .1), "Hand")
    bone("Target", (3, 0), (3.3, .2))
    if constraint:
        assert ops.armature.constraint_add(bone="Hand", type=constraint) == DONE
        if settings:
            rig.bone_constraint_set("Hand", 0, **settings)
    doc.frame_current = 10
    for name, by in (("Arm", .6), ("Hand", .15), ("Target", .7)):
        rig.bone_set(name, angle=next(b for b in rig.bones if b["name"] == name)["angle"] + by)
    doc.frame_current = 0
    doc.frame_current = 10
    ops.armature.select_none()
    return rig


def ends(rig):
    return {b["name"]: [tuple(b[e][:2]) for e in ("head", "tail")] for b in rig.bones}


def apart(a, b):
    return max(math.dist(p, q) for p, q in zip(a, b))


def turned(p, degrees):
    c, s = math.cos(math.radians(degrees)), math.sin(math.radians(degrees))
    return (p[0] * c - p[1] * s, p[0] * s + p[1] * c)


INDEPENDENT, HALF = ("INDEPENDENT_ANGLE", {}), ("INDEPENDENT_ANGLE", {"influence": .5})
COPY, LIMIT = ("COPY_ROTATION", {"target": "Target", "influence": .5}), ("LIMIT_ANGLE", {"min_angle": -.1, "max_angle": .1})
for (constraint, settings), size in (((None, {}), (1, 1)), (INDEPENDENT, (1, 1)), (INDEPENDENT, (-1, 1)), (HALF, (1, 1)), (COPY, (1, 1)),
                                     (LIMIT, (1, 1))):
    for picked in (("Hand",), ("Finger",), ("Arm", "Hand"), ("Hand", "Finger")):
        for what, options, map in (("moved", {"move_x": ".2", "move_y": ".1"}, lambda p: (p[0] + .2, p[1] + .1)),
                                   ("turned", {"angle": "20", "origin_x": "0", "origin_y": "0"}, lambda p: turned(p, 20)),
                                   ("sized", {"scale_x": "1.2", "scale_y": "1.2", "origin_x": "0", "origin_y": "0"},
                                    lambda p: (p[0] * 1.2, p[1] * 1.2))):
            if constraint == "LIMIT_ANGLE" and what == "turned" and "Hand" in picked and "Arm" not in picked:
                continue  # Held at its limit: it can't turn on.
            case = (constraint, settings, size, picked, what)
            rig = scene(constraint, size, **settings)
            was = ends(rig)
            for name in picked:
                rig.select_bone(name, extend=True)
            assert ops.armature.transform(**options) == DONE
            for again in range(2):
                now = ends(rig)
                for name in was:
                    goal = [map(p) for p in was[name]] if name in picked else was[name]
                    assert apart(now[name], goal) < 3e-3, (case, name, "again" if again else "at once", goal, now[name])
                doc.frame_current = 0
                doc.frame_current = 10
            assert ops.ed.undo() == DONE
            doc.frame_current = 10
            assert max(apart(was[n], q) for n, q in ends(rig).items()) < 1e-5, case

# --- Moved by the box or by G, the hand keeps its angle and its keys say the same
keys = []
for op in ("translate", "transform"):
    rig = scene("INDEPENDENT_ANGLE")
    rig.select_bone("Hand")
    assert getattr(ops.armature, op)(move_x=".2", move_y=".1") == DONE
    hand = next(b for b in rig.bones if b["name"] == "Hand")
    keys.append((hand["angle"], *hand["position"]))
assert max(abs(a - b) for a, b in zip(*keys)) < 1e-4, keys

print("box, constrained bones: ok")
