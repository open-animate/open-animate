"""Keys put on a pinned arm that has none, by Insert Keyframe, a key button or a timeline row's key: IK held it between the
keys of the body, so what shows on the body's other poses is held, with Auto-Freeze Keys or without. With the body turned
there first and not keyed yet (Auto Keying off), the hand is keyed the way it shows.

Run with:  OpenAnimate --background --python tests/test_insert_key_pinned_arm.py
"""

import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
FIN = {'FINISHED'}
POSES = {5: 0.3, 12: -0.25, 20: 0.15}


def at(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def bone(layer, name):
    return next(b for b in layer.bones if b["name"] == name)


def scene(inside, freeze, turns=None):
    """A body turned on POSES; its arm, in the body's bone layer or in one inside, pinned to the scene and not keyed. With
    `turns` (its hips' and chest's on each frame) an IK Base holds the shoulder as well, and the hand turns with the arm."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.auto_key, doc.auto_freeze_keys = True, freeze
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Body"
    if inside:
        assert ops.layer.new_bone() == FIN
        layers.active.name = "Arm"
        if layers["Arm"].parent is None:
            assert ops.layer.move_to_group(group=str(layers["Body"].id)) == FIN
    home = "Arm" if inside else "Body"
    for layer, name, head, tail, parent in (
        ("Body", "hips", (0, 0), (0, 0.4), ""), ("Body", "chest", (0, 0.4), (0, 1), "hips"),
        (home, "upper", (0.2, 0.9), (0.8, 0.6), "" if inside else "chest"), (home, "lower", (0.8, 0.6), (1.3, 1), "upper"),
        (home, "hand", (1.3, 1), (1.6, 1), "lower"),
    ):
        layers.active = layers[layer]
        ops.armature.select_none()
        assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]),
                                     tail_y=str(tail[1]), parent=parent) == FIN
    if inside:
        layers.active = layers["Arm"]
        assert ops.armature.bone_parent_set(bone="upper", parent="chest", parent_layer=str(layers["Body"].id)) == FIN
    layers.active = layers[home]
    ops.armature.select_none()
    if turns:
        assert ops.armature.ik_base_add(bone="upper") == FIN
        ops.armature.select_none()
    assert ops.armature.ik_end_add(bone="lower") == FIN
    assert ops.armature.ik_pin_set(bone="lower", type="IK_END", to="SCENE") == FIN
    if turns:
        layers[home].bone_constraint_set("lower", 0, keep_angle=False)
    for frame, turn in (turns or POSES).items():
        at(frame)
        for name, turn in zip(("hips", "chest"), turn if turns else (turn, turn)):
            layers["Body"].bone_set(name, angle=bone(layers["Body"], name)["setup_angle"] + turn)
    return layers[home]


def pose(arm):
    return [tuple(arm.to_document(bone(arm, name)[end])) for name in ("upper", "lower", "hand") for end in ("head", "tail")]


def film(arm, frames=POSES):
    out = {}
    for frame in frames:
        at(frame)
        out[frame] = pose(arm)
    return out


def off(a, b):
    return max(math.dist(p, q) for frame in a for p, q in zip(a[frame], b[frame]))


def insert(arm, frame):
    for layer in (layers["Body"], arm):
        layer.selected = True
    return ops.anim.keyframe_insert()


def button(arm, frame):
    return ops.anim.keyframe_toggle(layer=str(arm.id), paths='bones["upper"].angle')


def row(arm, frame):
    return ops.anim.keys_insert(layers=str(arm.id), frame=str(frame))


for inside in (False, True):
    for freeze in (True, False):
        for frame in (5, 8):
            for key in (insert, button, row):
                arm = scene(inside, freeze)
                frames = sorted({*POSES, frame})
                was = film(arm, frames)
                at(frame)
                assert key(arm, frame) == FIN
                assert frame in [k["frame"] for k in arm.keyframes('bones["upper"].angle')]
                now = film(arm, frames)
                assert off(was, now) < 1e-4, (inside, freeze, frame, key.__name__, round(off(was, now), 4))

        # The body turned on 5 and not keyed yet: Insert Keyframe keys what shows, the hand too, and the other poses stay.
        arm = scene(inside, freeze)
        was = film(arm)
        at(5)
        doc.auto_key = False
        layers["Body"].bone_set("hips", angle=bone(layers["Body"], "hips")["angle"] + 0.3)
        shown = {5: pose(arm)}
        assert off({5: was[5]}, shown) > 0.02
        assert insert(arm, 5) == FIN
        now = film(arm)
        assert off(shown, now) < 3e-3, (inside, freeze, "turned, then keyed", round(off(shown, now), 4))
        del was[5]
        assert off(was, now) < 0.01, (inside, freeze, "turned, the others", round(off(was, now), 4))

# With the shoulder held as well the arm bends a hair another way on the pose nearest the key, less than is let go further out:
# that one stays where it was exactly.
for inside, frame, turns in ((False, 13, {4: (0.2, 0.2), 13: (-0.4, 0.3)}), (True, 8, {2: (-0.3, -0.4), 17: (-0.3, -0.2)})):
    for key in (insert, row):
        arm = scene(inside, True, turns)
        was = film(arm, turns)
        at(frame)
        assert key(arm, frame) == FIN
        now = film(arm, turns)
        assert off(was, now) < 1e-3, (inside, frame, key.__name__, "the nearest pose", round(off(was, now), 4))

# A fix that follows the hips (and a knob), bending the arm on one of their poses. Between two poses IK turns the hips as well:
# keyed so, they have the fix play otherwise, which the arm's keys make up for. The hand is in the arm's bone layer.
for on, name, by, frame in ((12, "upper", 0.4, 9), (12, "upper", 0.4, 15)):
    for key in (insert, button, row):
        arm = scene(False, True)
        doc.frame_current = 0
        ops.armature.select_none()
        assert ops.armature.bone_add(name="knob", head_x="2", head_y="2", tail_x="2.3", tail_y="2", parent="") == FIN
        for at_frame, turn in ((5, -0.2), (12, 0.3), (20, 0)):
            at(at_frame)
            arm.bone_set("knob", angle=bone(arm, "knob")["setup_angle"] + turn)
        at(on)
        ops.armature.select_none()
        for driver in ("hips", "knob"):
            arm.select_bone(driver, extend=True)
        assert ops.armature.bone_fix_new(bones="hips,knob") == FIN
        arm.bone_set(name, angle=bone(arm, name)["angle"] + by)
        at(0)
        assert ops.anim.action_set(name="") == FIN
        was = film(arm, (*POSES, frame))
        at(frame)
        assert key(arm, frame) == FIN
        now = film(arm, (*POSES, frame))
        assert off(was, now) < 1e-3, (on, name, key.__name__, "a fix playing", round(off(was, now), 4))

print("test_insert_key_pinned_arm ok")
