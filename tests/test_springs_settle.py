"""Where springs (Dynamics) leave a bone once all has stopped, and Bake Dynamics: where it points without them, whether a
turn of its parent comes from keys, a dial's action or a 2 Axis Controller's, under a flipped parent and flipped itself;
hung from a bone of a bone group around its own, the same whichever way a frame is reached; and the bake moves as the
springs did where other constraints shape the bone too, or says which bone they hold. And Keep Poses, which leaves the way
an action slides a bone as it was when the bone's rest turns.

Run with:  OpenAnimate --background --python tests/test_springs_settle.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}


def new_rig():
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.frame_end = 60
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    return layers.active


def add(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent=parent) == FIN, name


def only(rig, name):
    layers.active = rig
    ops.armature.select_none()
    rig.select_bone(name)


def turn(rig, name, degrees):
    only(rig, name)
    assert ops.armature.rotate(angle=str(degrees)) == FIN


def constrain(rig, name, kind, **settings):
    only(rig, name)
    assert ops.armature.constraint_add(type=kind, bone=name) == FIN, kind
    at = [i for i, c in enumerate(rig.bone_constraints(name)) if c["type"] == kind][-1]
    if settings:
        rig.bone_constraint_set(name, at, **settings)


def points(rig, name, frame):
    """The way the bone points on a frame, in degrees."""
    doc.frame_current = frame
    b = next(b for b in rig.bones if b["name"] == name)
    return math.degrees(math.atan2(b["tail"][1] - b["head"][1], b["tail"][0] - b["head"][0]))


def apart(a, b):
    return abs((a - b + 180.0) % 360.0 - 180.0)


def body_and_arm(rig):
    add("Body", (0, 0), (0, 1))
    add("Arm", (0, 1), (.7, 1), "Body")


# --- Turned by an action, a dial's or a knob's: settled where it points without the springs -------------------------------
for knob in (False, True):
    for turned in ("Body", "Arm"):
        rig = new_rig()
        body_and_arm(rig)
        add("Dial", (3, 0), (3.5, 0))
        only(rig, "Dial")
        if knob:
            assert ops.armature.bone_convert(type="CONTROLLER_2D") == FIN
            assert ops.armature.controller_action_new(side="UP") == FIN
        else:
            assert ops.armature.bone_turn_action_new(direction="CCW") == FIN
        doc.frame_current = 10
        turn(rig, turned, -40)
        ops.anim.action_set(name="")
        for frame, value in ((6, 0), (12, 1)):
            doc.frame_current = frame
            only(rig, "Dial")
            if knob:
                rig.bone_set("Dial", knob=(0, 10 * value))
            else:
                rig.bone_set("Dial", angle=math.radians(90 * value))
            ops.anim.keyframe_insert()
        plain = points(rig, "Arm", 58)
        assert abs(plain) > 10, (knob, turned, plain)
        doc.frame_current = 0
        constrain(rig, "Arm", "DYNAMICS")
        assert apart(points(rig, "Arm", 58), plain) < 1, ("a knob" if knob else "a dial", turned, points(rig, "Arm", 58), plain)

# --- Under a parent flipped, or flipped itself: not the opposite way ------------------------------------------------------
for whose in ("Body", "Arm"):
    for flip in ((1, 1), (-1, 1), (1, -1), (-1, -1)):
        rig = new_rig()
        body_and_arm(rig)
        rig.bone_set(whose, scale=flip)
        doc.frame_current = 12
        turn(rig, "Body", 30)
        plain = points(rig, "Arm", 58)
        doc.frame_current = 0
        constrain(rig, "Arm", "DYNAMICS")
        assert apart(points(rig, "Arm", 58), plain) < 1, (whose, flip, points(rig, "Arm", 58), plain)

# --- Hung from a bone of the bone group around it: as in one group, and the same however the frame is reached --------------
seen = {}
for hung in (False, True):
    for springy_above in (False, True):
        rig = new_rig()
        add("Body", (0, 0), (0, 1))
        if hung:
            assert ops.layer.new_bone() == FIN
            hair = layers.active
            hair.name = "Hair"
            if hair.parent is None or hair.parent.id != rig.id:
                assert ops.layer.move_to_group(group=str(rig.id)) == FIN
            layers.active = hair = layers["Hair"]
            add("Strand", (0, 1), (.7, 1))
            assert ops.armature.bone_parent_set(bone="Strand", parent="Body", parent_layer=str(rig.id)) == FIN
        else:
            hair = rig
            add("Strand", (0, 1), (.7, 1), "Body")
        rig = layers["Rig"]
        for frame, degrees in ((6, 1), (12, -60), (18, 60)):
            doc.frame_current = frame
            turn(rig, "Body", degrees)
        doc.frame_current = 0
        if springy_above:
            constrain(rig, "Body", "DYNAMICS")
        constrain(hair, "Strand", "DYNAMICS")
        ways = []
        for way in ([14], [30, 14], range(1, 15), [18, 12, 14]):
            doc.frame_current = 0
            layers.active = hair
            ops.armature.dynamics_clear_cache()
            for frame in way:
                angle = points(hair, "Strand", frame)
            ways.append(angle)
        assert max(apart(a, ways[0]) for a in ways) < .01, (hung, springy_above, ways)
        seen[hung, springy_above] = ways[0]
assert apart(seen[False, False], seen[True, False]) < .1, seen
# (Springy above too, in one group they are one strand, its reach longer: nearly the same.)
assert apart(seen[False, True], seen[True, True]) < 3, seen
assert apart(seen[True, False], seen[True, True]) > 1, seen

# --- Baked: the same motion where another constraint shapes the bone, and said where one has the last word ----------------
for kind, settings, held in ((None, {}, False), ("INDEPENDENT_ANGLE", {}, False), ("CHILD_OF", {"target": "Aim"}, False),
                             ("TRACK_TO", {"target": "Aim", "influence": .5}, False), ("LIMIT_ANGLE", {"min_angle": -3., "max_angle": 3.}, False),
                             ("COPY_ROTATION", {"target": "Aim", "target_space": "WORLD", "owner_space": "WORLD"}, True)):
    rig = new_rig()
    body_and_arm(rig)
    add("Aim", (2, 2), (2.5, 2))
    for frame, body, aim in ((4, 0, 0), (9, 50, 40), (15, -20, -30)):
        doc.frame_current = frame
        turn(rig, "Body", body or .001)
        turn(rig, "Aim", aim or .001)
    doc.frame_current = 0
    if kind:
        constrain(rig, "Arm", kind, **settings)
    constrain(rig, "Arm", "DYNAMICS")
    frames = (3, 6, 8, 10, 12, 14, 18, 25, 40)
    live = [points(rig, "Arm", f) for f in frames]
    doc.frame_current = 0
    layers.active = rig
    assert ops.armature.dynamics_bake() == FIN
    said = str(oanim.wm.banner_report())
    baked = [points(rig, "Arm", f) for f in frames]
    off = max(apart(a, b) for a, b in zip(live, baked))
    if held:
        assert "Arm moves a little differently" in said, (kind, said, off)
    else:
        assert off < .05 and "differently" not in said, (kind, off, live, baked, said)
    assert max(abs(a) for a in baked) < 1e4

# --- Keep Poses: an action that slides a bone goes on sliding it the same way ----------------------------------------------
for what in ("Head", "Jaw"):
    rig = new_rig()
    add("Knob", (3, 0), (3.5, 0))
    add("Head", (0, 0), (0, 1))
    add("Jaw", (0, -.1), (.3, -.4), "Head")
    only(rig, "Knob")
    assert ops.armature.bone_turn_action_new(direction="CCW") == FIN
    doc.frame_current = 10
    only(rig, "Jaw")
    assert ops.armature.translate(move_x=".3", move_y=".1") == FIN
    ops.anim.action_set(name="")
    doc.frame_current = 10
    turn(rig, "Knob", 90)
    ops.armature.select_all()
    ops.anim.keyframe_insert()

    def jaw():
        doc.frame_current = 5
        doc.frame_current = 10
        b = next(b for b in rig.bones if b["name"] == "Jaw")
        return tuple(b["head"]) + tuple(b["tail"])

    was = jaw()
    doc.frame_current = 0
    only(rig, what)
    assert ops.armature.rotate(angle="40", keep_poses="1") == FIN
    now = jaw()
    assert max(abs(a - b) for a, b in zip(was, now)) < 1e-4, (what, was, now)

print("test_springs_settle: ok")
