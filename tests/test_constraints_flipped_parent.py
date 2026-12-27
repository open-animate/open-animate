"""Bone constraints that turn a bone, under a parent flipped or sized unlike along and across on frame 0: what they turn
is an angle in the parent's axes, which goes the other way under a flip.

- A rig flipped at its root is the mirror image of itself unflipped on a posed frame, whichever constraint is on it.
- Track To points at its target and Stretch To reaches it, under uneven sizes too.
- Follow Point turns the bone as its points turn.
- An IK End's Keep Angle keeps the angle its bone's children show, pinned and dragged.

Run with:  OpenAnimate --background --python tests/test_constraints_flipped_parent.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}


def rig():
    return next(l for l in layers.all() if l.name == "Rig")


def new_rig(bones, root_scale):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    for name, head, tail, parent in bones:
        assert ops.armature.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]),
                                     tail_y=repr(tail[1]), parent=parent) == FIN
        ops.armature.select_none()
    rig().bone_set("Root", scale=root_scale)
    layers.active = rig()


def constrain(bone, kind, **values):
    layers.active = rig()
    assert ops.armature.constraint_add(bone=bone, type=kind) == FIN
    n = len(rig().bone_constraints(bone)) - 1
    if values:
        rig().bone_constraint_set(bone, n, **values)
    return n


def look(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def ends(name):
    b = next(b for b in rig().bones if b["name"] == name)
    return b["head"], b["tail"]


def direction(name):
    h, t = ends(name)
    return math.atan2(t[1] - h[1], t[0] - h[0])


def turn(a, b):
    return math.remainder(b - a, 2 * math.pi)


ARM = (("Root", (0, -1), (0, -0.5), ""), ("Arm", (0, 0), (0.8, 0.2), "Root"), ("Hand", (0.8, 0.2), (1.3, 0.3), "Arm"),
       ("Goal", (1, 2), (1.3, 2), "Root"))


def posed(root_scale, kind, values, hand=0.6):
    """The arm and the goal posed the same way whatever the root's size."""
    new_rig(ARM, root_scale)
    constrain("Hand", kind, **values)
    doc.frame_current = 12
    for name, by in (("Arm", 0.5), ("Goal", 0.4), ("Hand", hand)):
        angle = next(b for b in rig().bones if b["name"] == name)["angle"]
        rig().bone_set(name, angle=angle + by)
    at = next(b for b in rig().bones if b["name"] == "Goal")["position"]
    rig().bone_set("Goal", position=(at[0] + 0.3, at[1] - 0.6))
    look(12)
    return {n: ends(n) for n in ("Arm", "Hand", "Goal")}


# --- The flipped rig is the mirror image -----------------------------------------------------------------------------------
for kind, values in (("TRACK_TO", {"target": "Goal"}), ("TRACK_TO", {"target": "Goal", "influence": 0.5}),
                     ("STRETCH_TO", {"target": "Goal"}), ("CHILD_OF", {"target": "Goal"}),
                     ("CHILD_OF", {"target": "Goal", "influence": 0.5}), ("INDEPENDENT_ANGLE", {}),
                     ("INDEPENDENT_ANGLE", {"influence": 0.5}), ("COPY_ROTATION", {"target": "Goal"}),
                     ("LIMIT_ANGLE", {"min_angle": -0.1, "max_angle": 0.1})):
    as_is, flipped = posed((1, 1), kind, values), posed((-1, 1), kind, values)
    for name in as_is:
        for p, q in zip(as_is[name], flipped[name]):
            assert math.dist((-p[0], p[1]), q) < 1e-4, ("the mirror image", kind, values, name, p, q)

# --- At its target under a parent sized unlike along and across, flipped or not -----------------------------------------
for scale in ((1.6, 0.7), (-1.6, 0.7), (0.5, 1.4), (1.0, -1.0)):
    at = posed(scale, "TRACK_TO", {"target": "Goal"})
    head, goal = at["Hand"][0], at["Goal"][0]
    off = turn(direction("Hand"), math.atan2(goal[1] - head[1], goal[0] - head[0]))
    assert abs(off) < 1e-4, ("Track To points at its target", scale, off)
    at = posed(scale, "STRETCH_TO", {"target": "Goal"})
    assert math.dist(at["Hand"][1], at["Goal"][0]) < 1e-4, ("Stretch To reaches it", scale, at["Hand"][1], at["Goal"][0])
    # Independent Angle at full: turned as if its parents had never turned.
    at = posed(scale, "INDEPENDENT_ANGLE", {}, hand=0.0)
    now = direction("Hand")
    doc.frame_current = 0
    assert abs(turn(direction("Hand"), now)) < 1e-4, ("Independent Angle holds", scale, direction("Hand"), now)

# --- Follow Point with Rotation: as far as its points turn, the way they turn ---------------------------------------------
for scale in ((1, 1), (-1, 1), (1, -1), (1.6, 0.7)):
    for two in (False, True):
        new_rig((("Root", (0, -1), (0, -0.5), ""), ("Pin", (0.2, 0.1), (0.6, 0.2), "Root")), scale)
        made = {}
        for name, size in (("Sheet", 0.8), ("Cage", 1.0)):
            ops.layer.select_none()
            assert ops.layer.new() == FIN
            made[name] = layers.active
            made[name].name = name
            assert made[name].add_primitive("BOX", [(-size, -size), (size, size)])
            if made[name].parent is not None:
                assert ops.layer.move_to_group(group="0") == FIN
                made[name] = next(l for l in layers.all() if l.name == name)
        sheet, cage = made["Sheet"], made["Cage"]
        layers.active = sheet
        assert ops.object.modifier_add(type="CAGE_DEFORM") == FIN
        n = len(sheet.modifiers) - 1
        sheet.modifier_set(n, layer="Cage", shape=cage.shapes[0][0])
        c = constrain("Pin", "FOLLOW_POINT")
        rig().bone_constraint_set("Pin", c, follow_deform=("Sheet", sheet.modifiers[n]["name"]))
        rig().bone_constraint_set("Pin", c, **({"follow_points": 2} if two else {}))
        rig().bone_constraint_set("Pin", c, follow_rotation=True)
        rest = direction("Pin")
        corners = [p[:2] for p in cage.points]
        doc.frame_current = 10
        for i, (x, y) in enumerate(corners):
            cage.set_point(i, (x * math.cos(0.4) - y * math.sin(0.4), x * math.sin(0.4) + y * math.cos(0.4)))
        look(10)
        told = rig().bone_constraints("Pin")[c]["follow_turn"]
        assert told > 0.2, ("the points turn", scale, two, told)
        shown = turn(rest, direction("Pin"))
        assert abs(shown - told) < 1e-4, ("Follow Point turns it as they turn", scale, two, told, shown)

# --- An IK End's Keep Angle: the foot shows its angle while the leg reaches ------------------------------------------------
LEG = (("Root", (0, 0.4), (0, 0.2), ""), ("Thigh", (0, 0), (0.1, -1.0), "Root"), ("Calf", (0.1, -1.0), (0.0, -2.0), "Thigh"),
       ("Foot", (0.0, -2.0), (0.4, -2.1), "Calf"))
between = {}
for scale in ((1, 1), (-1, 1), (1.3, 0.8)):
    new_rig(LEG, scale)
    assert ops.armature.ik_base_add(bone="Thigh") == FIN
    assert ops.armature.ik_end_add(bone="Calf") == FIN
    rest = direction("Foot")
    side = -1 if scale[0] < 0 else 1
    doc.frame_current = 10
    goal = (0.5 * side, -1.3)
    assert ops.armature.ik_drag(bone="Calf", x=repr(goal[0]), y=repr(goal[1])) == FIN
    look(10)
    assert abs(turn(rest, direction("Foot"))) < 1e-3, ("dragged, the foot keeps its angle", scale, rest, direction("Foot"))
    # Pinned to the scene, the frames between two keys keep it as well.
    doc.frame_current = 0
    assert ops.armature.ik_pin_set(bone="Calf", type="IK_END", to="SCENE") == FIN
    for f in (0, 10):
        doc.frame_current = f
        ops.armature.select_all()
        assert ops.anim.keyframe_insert() == FIN
    doc.frame_current = 20
    rig().bone_set("Thigh", angle=next(b for b in rig().bones if b["name"] == "Thigh")["angle"] + 0.5)
    ops.armature.select_all()
    assert ops.anim.keyframe_insert() == FIN
    look(15)
    between[scale] = direction("Foot")
flat = turn(math.pi - between[(1, 1)], between[(-1, 1)])
assert abs(flat) < 1e-3, ("pinned, the flipped leg's foot is the mirror image between its keys", between, flat)

print("Constraints under a flipped parent tests passed")
