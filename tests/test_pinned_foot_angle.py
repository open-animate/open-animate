"""A foot its leg's IK End keeps the angle of (Keep Angle) points the same way after the hips are moved, whether that makes keys or not.

Run with:  OpenAnimate --background --python tests/test_pinned_foot_angle.py

With Auto Keying off the leg was turned for the ankle to stay on its pin, and the foot went round with it.
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
DONE = {"FINISHED"}


def bone(layer, name, head, tail, parent=""):
    layers.active = layers[layer]
    ops.armature.select_none()
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent=parent) == DONE


def bone_layer(name, inside=None):
    if inside:
        layers.active = layers[inside]
    else:
        ops.layer.select_none()
    assert ops.layer.new_bone() == DONE
    layers.active.name = name
    if inside and layers[name].parent is None:
        assert ops.layer.move_to_group(group=str(layers[inside].id)) == DONE


def ends(layer, name):
    b = next(b for b in layers[layer].bones if b["name"] == name)
    return [layers[layer].to_document(b[e][:2]) for e in ("head", "tail")]


def turn(layer, name, by, frame):
    """Keyed turned `by` radians from its setup on `frame`."""
    doc.frame_current = frame
    b = next(b for b in layers[layer].bones if b["name"] == name)
    layers[layer].bone_set(name, angle=b["setup_angle"] + by)


def scene(inner, bends):
    """Hips and a leg, the foot pinned to the scene at the ankle: in one bone layer, or the leg in one inside. Gives its layer."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.auto_key_mode = True, "ADD_REPLACE"
    doc.frame_current = 0
    bone_layer("Body")
    bone("Body", "Root", (-.3, 1), (0, 1))
    bone("Body", "Hips", (0, 1), (.3, 1.05), "Root")
    leg = "Body"
    if inner:
        leg = "Leg"
        bone_layer(leg, "Body")
    bone(leg, "Thigh", (.3, 1), (.6, .45), "" if inner else "Hips")
    if inner:
        assert ops.armature.bone_parent_set(bone="Thigh", parent="Hips", parent_layer=str(layers["Body"].id)) == DONE
    bone(leg, "Shin", (.6, .45), (.3, -.1), "Thigh")
    bone(leg, "Foot", (.3, -.1), (.55, -.15), "Shin")
    if not inner:
        assert ops.armature.ik_base_add(bone="Hips") == DONE
    assert ops.armature.ik_end_add(bone="Foot") == DONE
    assert ops.armature.ik_pin_set(bone="Foot", type="IK_END", to="SCENE") == DONE
    for name, by, frame in bends:
        turn(leg if name in ("Thigh", "Shin", "Foot") else "Body", name, by, frame)
    doc.frame_current = 0
    doc.frame_current = 10
    layers.active = layers["Body"]
    ops.armature.select_none()
    layers["Body"].select_bone("Hips")
    return leg


def way(leg):
    head, tail = ends(leg, "Foot")
    return math.degrees(math.atan2(tail[1] - head[1], tail[0] - head[0]))


# --- Moved, turned, sized and stretched, with Auto Keying on and off and for keys there already alone: the ankle stays and the
# foot points the same way in all three, as while it is dragged
STEPS = (("translate", {"move_x": ".1", "move_y": "-.05"}), ("rotate", {"angle": "6"}), ("resize", {"scale": "1.1"}),
         ("transform", {"angle": "4", "move_x": ".05", "origin_x": "0", "origin_y": "1"}),
         ("bone_drag", {"bone": "Hips", "part": "TIP", "stretch": "1", "x": ".3", "y": "1.05", "to_x": ".35", "to_y": "1"}))
for inner in (False, True):
    for bends in ((), (("Hips", .08, 20),), (("Foot", .2, 5),)):
        for op, options in STEPS:
            shown = {}
            for mode in ("ON", "OFF", "REPLACE"):
                leg = scene(inner, bends)
                ankle, before = ends(leg, "Foot")[0], way(leg)
                doc.auto_key = mode != "OFF"
                doc.auto_key_mode = "REPLACE" if mode == "REPLACE" else "ADD_REPLACE"
                assert getattr(ops.armature, op)(**options) == DONE
                assert math.dist(ankle, ends(leg, "Foot")[0]) < 1e-3, (inner, bends, op, mode, ankle, ends(leg, "Foot")[0])
                shown[mode] = way(leg)
                assert ops.ed.undo() == DONE
                assert abs(way(leg) - before) < .01, (inner, bends, op, mode, "undone")
            assert max(shown.values()) - min(shown.values()) < .1, (inner, bends, op, shown)

for inner in (False, True):
    leg = scene(inner, ())
    doc.auto_key = False
    before, seen = way(leg), []
    assert oanim.wm.bone_rotate_drag((2, 9, 6), during=lambda degrees: seen.append(way(leg) - before - degrees))
    assert max(map(abs, seen)) < .1 and abs(way(leg) - before - 6) < .1, (inner, seen, way(leg) - before)
doc.auto_key, doc.auto_key_mode = True, "ADD_REPLACE"

# --- With Auto-Freeze Keys on, an edit on another frame leaves both as they were on the poses the hips have, the leg with no keys
# of its own there
assert doc.auto_freeze_keys
HIPS = ((6, -.35, .2), (12, -.1, -.1))
for inner in (False, True):
    for picked in ("Thigh", "Shin", "Foot", "Hips"):
        for op, options in (("rotate", {"angle": "8"}), ("translate", {"move_x": ".05", "move_y": "-.05"}), ("ik_drag", {})):
            if (op == "ik_drag" and picked != "Foot") or (op == "translate" and picked != "Hips"):
                continue
            leg = scene(inner, ())
            hips = next(b for b in layers["Body"].bones if b["name"] == "Hips")
            for frame, down, by in HIPS:
                doc.frame_current = frame
                x, y = hips["position"]
                layers["Body"].bone_set("Hips", position=(x + .05, y + down), angle=hips["setup_angle"] + by)
            was = {}
            for frame, _, _ in HIPS:
                doc.frame_current = frame
                was[frame] = ends(leg, "Foot")[0], way(leg)
            doc.frame_current = 18
            on = "Body" if picked == "Hips" else leg
            for name in {"Body", leg}:
                layers.active = layers[name]
                ops.armature.select_none()
            layers.active = layers[on]
            layers[on].select_bone(picked)
            if op == "ik_drag":
                x, y = ends(leg, "Foot")[0]
                options = {"bone": "Foot", "type": "IK_END", "x": str(x + .05), "y": str(y + .08)}
            assert getattr(ops.armature, op)(**options) == DONE
            for frame, (ankle, pointed) in was.items():
                doc.frame_current = frame
                turned = (way(leg) - pointed + 180) % 360 - 180
                assert abs(turned) < .3, (inner, picked, op, frame, "the foot turned", turned)
                assert math.dist(ankle, ends(leg, "Foot")[0]) < 2e-3, (inner, picked, op, frame, "the ankle moved")

print("pinned foot, its angle: ok")
