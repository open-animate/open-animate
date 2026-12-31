"""A hand in a bone layer of its own, hung from a pinned arm with Keep Angle: IK turns it back as it turns the arm, and where
the arm is keyed it stands by its own keys. So an edit of the arm, or a key put on it, holds the hand's other poses with the arm's.

Run with:  OpenAnimate --background --python tests/test_pinned_arm_hand_hung.py
"""

import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
FIN = {'FINISHED'}
POSES = {5: 0.2, 12: -0.1, 18: 0.25, 24: 0.05}


def at(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def bone(layer, name):
    return next(b for b in layer.bones if b["name"] == name)


def add(layer, name, head, tail, parent="", hung=None):
    layers.active = layers[layer]
    ops.armature.select_none()
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]),
                                 tail_y=str(tail[1]), parent="" if hung else parent) == FIN
    if hung:
        layers.active = layers[layer]
        assert ops.armature.bone_parent_set(bone=name, parent=parent, parent_layer=str(layers[hung].id)) == FIN


def group(name, inside=None):
    assert ops.layer.new_bone() == FIN
    layers.active.name = name
    held = layers[name].parent
    if inside and (held is None or held.id != layers[inside].id):
        assert ops.layer.move_to_group(group=str(layers[inside].id)) == FIN


def scene(arm_inside, hand_keyed):
    """A body turned on POSES, its arm (in a bone layer inside, or in the body's) pinned to the scene, the hand in one more."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.auto_key = doc.auto_freeze_keys = True
    group("Body")
    add("Body", "hips", (0, 0), (0, 0.8))
    home = "Body"
    if arm_inside:
        home = "Arm"
        group("Arm", "Body")
    add(home, "upper", (0.2, 0.9), (0.9, 0.6), "hips", "Body" if arm_inside else None)
    add(home, "lower", (0.9, 0.6), (1.4, 1), "upper")
    group("Hand", home)
    add("Hand", "hand", (1.4, 1), (1.7, 1), "lower", home)
    layers.active = layers[home]
    ops.armature.select_none()
    assert ops.armature.ik_end_add(bone="lower") == FIN
    assert ops.armature.ik_pin_set(bone="lower", type="IK_END", to="SCENE") == FIN
    for frame, turn in POSES.items():
        at(frame)
        layers["Body"].bone_set("hips", angle=bone(layers["Body"], "hips")["setup_angle"] + turn)
        if hand_keyed:
            layers["Hand"].bone_set("hand", angle=bone(layers["Hand"], "hand")["setup_angle"] + turn)
    return layers[home]


def film(arm, frames):
    out = {}
    for frame in frames:
        at(frame)
        out[frame] = [tuple(layer.to_document(bone(layer, name)["tail"]))
                      for layer, name in ((arm, "upper"), (arm, "lower"), (layers["Hand"], "hand"))]
    return out


def off(a, b, frames):
    return max(math.dist(p, q) for frame in frames for p, q in zip(a[frame], b[frame]))


def turn(arm, name, by):
    layers.active = arm
    ops.armature.select_none()
    arm.select_bone(name)
    assert ops.armature.rotate(angle=str(by)) == FIN


for arm_inside in (False, True):
    for hand_keyed in (False, True):
        for name in ("upper", "lower"):
            for by in (0.001, 10):
                arm = scene(arm_inside, hand_keyed)
                was = film(arm, POSES)
                at(12)
                turn(arm, name, by)
                now = film(arm, POSES)
                stay = [f for f in POSES if f != 12 or by < 1]
                assert off(was, now, stay) < 0.01, (arm_inside, hand_keyed, name, by, round(off(was, now, stay), 4))
        # A key put on the arm: the hand is where it was on that frame too.
        for frame in (12, 15):
            arm = scene(arm_inside, hand_keyed)
            was = film(arm, (*POSES, frame))
            at(frame)
            assert ops.anim.keyframe_toggle(layer=str(arm.id), paths='bones["upper"].angle') == FIN
            now = film(arm, (*POSES, frame))
            assert off(was, now, was) < 0.01, (arm_inside, hand_keyed, "key", frame, round(off(was, now, was), 4))
        # Insert Keyframe on the arm's bone layer alone: it shows so at once, without going to another frame.
        arm = scene(arm_inside, hand_keyed)
        was = film(arm, (12,))
        for layer in layers.all():
            layer.selected = layer.id == arm.id
        layers.active = arm
        assert ops.anim.keyframe_insert() == FIN
        tip = tuple(layers["Hand"].to_document(bone(layers["Hand"], "hand")["tail"]))
        assert math.dist(tip, was[12][2]) < 0.01, (arm_inside, hand_keyed, "just keyed", round(math.dist(tip, was[12][2]), 4))

print("test_pinned_arm_hand_hung ok")
