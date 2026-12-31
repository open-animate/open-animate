"""An edit on one frame leaves the poses keyed on others as they show, where IK holds a pinned hand there: the hand on its pin, and
the arm bent as it was.

Run with:  OpenAnimate --background --python tests/test_pinned_hand_later_poses.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
DONE = {"FINISHED"}
PIN = (2.1, 1)


def bone(layer, name, head, tail, parent=""):
    layers.active = layers[layer]
    ops.armature.select_none()
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent=parent) == DONE


def scene(inner=False, connected=False):
    """Hips, chest, arm, forearm and hand, the hand pinned to the scene: in one bone layer, or the arm in one inside, hung from
    the chest. Gives the arm's bone layer's name."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current = 0
    ops.layer.select_none()
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Body"
    bone("Body", "Hips", (0, -.6), (0, 0))
    bone("Body", "Chest", (0, 0), (.2, .8), "Hips")
    arm = "Body"
    if inner:
        arm = "Arm"
        layers.active = layers["Body"]
        assert ops.layer.new_bone() == DONE
        layers.active.name = arm
        if layers[arm].parent is None:
            assert ops.layer.move_to_group(group=str(layers["Body"].id)) == DONE
    bone(arm, "Up", (.2, .8), (1, 1), "" if inner else "Chest")
    if inner:
        assert ops.armature.bone_parent_set(bone="Up", parent="Chest", parent_layer=str(layers["Body"].id)) == DONE
    elif connected:
        assert ops.armature.bone_relations_set(bone="Up", connected="1") == DONE
    bone(arm, "Fore", (1, 1), (1.6, .8), "Up")
    bone(arm, "Hand", (1.6, .8), PIN, "Fore")
    assert ops.armature.ik_end_add(bone="Hand") == DONE
    if not inner:
        assert ops.armature.ik_base_add(bone="Chest") == DONE
    assert ops.armature.ik_pin_set(bone="Hand", type="IK_END", to="SCENE") == DONE
    return arm


def ends(layer, name):
    b = next(b for b in layers[layer].bones if b["name"] == name)
    return [layers[layer].to_document(b[e][:2]) for e in ("head", "tail")]


def apart(a, b):
    return max(math.dist(p, q) for p, q in zip(a, b))


def off_pin(arm):
    return math.dist(ends(arm, "Hand")[1], PIN)


def turn(layer, name, by, frame):
    """Keyed turned `by` radians from its setup on `frame`."""
    doc.frame_current = frame
    b = next(b for b in layers[layer].bones if b["name"] == name)
    layers[layer].bone_set(name, angle=b["setup_angle"] + by)


def pick(layer, *names):
    for other in layers:
        if other.type == "BONE":
            layers.active = other
            ops.armature.select_none()
    layers.active = layers[layer]
    for name in names:
        layers[layer].select_bone(name, extend=True)


def arm_shown(arm, frame):
    doc.frame_current = frame
    return [p for name in ("Up", "Fore", "Hand") for p in ends(arm, name)]


def arm_keys(arm):
    out = {}
    for name in ("Up", "Fore", "Hand"):
        try:
            out[name] = [k["frame"] for k in layers[arm].keyframes(f'bones["{name}"].angle')]
        except KeyError:
            out[name] = []
    return out


# --- The body keyed on later frames (and one before), the arm not, or on a frame before or after: moved on frame 8, the poses on
# the frames keyed stay, and the hand between them. A second edit there changes them no more, and each is one step of undo
EDITS = (("rotate", {"angle": "-4"}), ("translate", {"move_x": ".03"}), ("rotate", {"angle": "-4", "without_children": "1"}),
         ("resize", {"scale": "1.03"}))
for inner in (False, True):
    for bends in ((), (("Fore", .1, 8),), (("Fore", .12, 3),), (("Fore", .1, 3), ("Up", .1, 20)), (("Up", -.08, 14),), (("Up", -.08, 16),)):
        for op, options in EDITS:
            what = (inner, bends, op, options)
            arm = scene(inner)
            for name, by, frame in bends:
                turn(arm, name, by, frame)
                doc.frame_current = 0
            for by, frame in ((.04, 4), (-.05, 12), (-.02, 16)):
                turn("Body", "Hips", by, frame)
            # (The poses the body and the arm's bone layer both hold.)
            keyed = [f for _, _, f in bends if f >= 16] if inner else [4, 12, 16]
            was = {f: arm_shown(arm, f) for f in keyed}
            doc.frame_current = 8
            pick("Body", "Hips")
            hand = ends(arm, "Hand")[1]
            for again in range(2):
                assert getattr(ops.armature, op)(**options) == DONE
                assert math.dist(ends(arm, "Hand")[1], hand) < 1e-3, what
                for f in keyed:
                    now = arm_shown(arm, f)
                    assert apart(was[f], now) < 1e-3, (what, again, f, was[f], now, arm_keys(arm))
                doc.frame_current = 8
            for f in (9, 11, 13, 15, 18):
                doc.frame_current = f
                if not bends:
                    assert off_pin(arm) < 1e-3, (what, f, off_pin(arm))
            assert ops.ed.undo() == DONE and ops.ed.undo() == DONE
            assert all(apart(was[f], arm_shown(arm, f)) < 1e-5 for f in keyed), what

# --- An arm turned by hand on frame 8: the pose there is the new one, the others stay; so with the hand's own turn
for name in ("Up", "Fore", "Hand"):
    arm = scene()
    for by, frame in ((.04, 4), (-.05, 12), (-.02, 16)):
        turn("Body", "Hips", by, frame)
    was = {f: arm_shown(arm, f) for f in (4, 8, 12, 16)}
    doc.frame_current = 8
    pick(arm, name)
    assert ops.armature.rotate(angle="20") == DONE
    assert apart(was[8], arm_shown(arm, 8)) > .05
    for f in (4, 12, 16):
        assert apart(was[f], arm_shown(arm, f)) < 1e-3, (name, f, was[f], arm_shown(arm, f), arm_keys(arm))

# --- With the body keyed on many frames, one edit keys the arm on the poses beside it, not on every one
arm = scene()
for frame in range(4, 44, 4):
    turn("Body", "Hips", .04 if frame % 8 else -.05, frame)
doc.frame_current = 18
pick(arm, "Up")
assert ops.armature.rotate(angle="5") == DONE
doc.frame_current = 0
assert arm_keys(arm) == {name: [0, 16, 18, 20] for name in ("Up", "Fore", "Hand")}, arm_keys(arm)

# --- A pose beside the edit where the hand can't reach its pin: it stays as it showed, and isn't keyed off its pin for it, so the
# hand is on it on the frames beside
arm = scene()
for by, frame in ((-.03, 6), (.15, 12), (-.03, 18)):
    turn("Body", "Hips", by, frame)
doc.frame_current = 0
was = {f: arm_shown(arm, f) for f in (6, 12, 18)}
off = {}
for f in (6, 8, 12, 17, 18):
    doc.frame_current = f
    off[f] = off_pin(arm)
assert off[12] > .1 and max(off[f] for f in (6, 8, 17, 18)) < 1e-3, off
doc.frame_current = 8
pick("Body", "Hips")
assert ops.armature.rotate(angle="-3") == DONE
for f in (6, 12, 18):
    assert apart(was[f], arm_shown(arm, f)) < 1e-3, (f, was[f], arm_shown(arm, f), arm_keys(arm))
assert 8 in arm_keys(arm)["Up"]
for f in (6, 7, 8, 17, 18, 20):
    doc.frame_current = f
    assert off_pin(arm) < 1e-3, (f, off_pin(arm), arm_keys(arm))

# --- The arm in a bone layer inside with a pose of its own on frame 5, by another bone there or its own: the body has none on it and
# goes on through it to the key an edit on 10 gives it, and the arm on 5 is bent for that, its hand where it was
for bends in ((("Other", .3, 5),), (("Other", .3, 5), ("Fore", .1, 5)), (("Other", .3, 5), ("Fore", .1, 5), ("Hand", -.1, 14))):
    for op, options in (("rotate", {"angle": "9", "without_children": "1"}), ("transform", {"angle": "9", "origin_x": "0", "origin_y": "0"}),
                        ("rotate", {"angle": "-9"}), ("translate", {"move_x": ".08", "move_y": ".04"})):
        what = (bends, op, options)
        arm = scene(inner=True)
        bone(arm, "Other", (.5, -.5), (1, -.6))
        for name, by, frame in bends:
            turn(arm, name, by, frame)
        doc.frame_current = 0
        was = {f: arm_shown(arm, f)[-1] for f in (5, 10, 14, 20)}
        pick("Body", "Chest")
        doc.frame_current = 10
        assert getattr(ops.armature, op)(**options) == DONE
        for f in was:
            assert math.dist(was[f], arm_shown(arm, f)[-1]) < 1e-3, (what, f, was[f], arm_shown(arm, f)[-1], arm_keys(arm))
        for f in range(15) if len(bends) == 1 else ():
            doc.frame_current = f
            assert off_pin(arm) < 1e-3, (what, f, off_pin(arm), arm_keys(arm))
        assert ops.ed.undo() == DONE
        assert all(math.dist(was[f], arm_shown(arm, f)[-1]) < 1e-5 for f in was), what

# An edit that gives the arm keys of its place too (the body resized, what hangs from it carried by that): on the body's poses beside
# it the arm's place is as it was too, not on its way
for scale, turned in (("1.15", 7), ("1.1", -6), (".9", 5)):
    for frame in (8, 13):
        what = (scale, turned, frame)
        arm = scene(inner=True)
        bone(arm, "Other", (.5, -.5), (1, -.6))
        turn(arm, "Other", .3, 5)
        for by, at in ((-.05, 10), (-.03, 16)):
            turn("Body", "Hips", by, at)
        doc.frame_current = 0
        was = {f: arm_shown(arm, f) for f in range(21)}
        pick("Body", "Chest")
        doc.frame_current = frame
        assert ops.armature.transform(angle=str(turned), scale_x=scale, scale_y=scale, origin_x="0", origin_y="0") == DONE
        for f in range(21):
            assert math.dist(was[f][-1], arm_shown(arm, f)[-1]) < 1e-3, (what, f, was[f][-1], arm_shown(arm, f)[-1], arm_keys(arm))
        for f in (10, 16, 20):
            assert apart(was[f][-2:], arm_shown(arm, f)[-2:]) < 1e-3, (what, f)
        assert ops.ed.undo() == DONE

# The arm moved or sized itself, which gives it a key of its place or its size alone: on the body's poses it stands where it did
for edit in (lambda: ops.armature.translate(move_x=".06", move_y="-.04"), lambda: ops.armature.resize(scale="1.08")):
    for frame, poses in ((8, (10, 16, 20)), (13, (5, 10, 16, 20))):
        arm = scene(inner=True)
        for by, at in ((-.05, 10), (-.03, 16)):
            turn("Body", "Hips", by, at)
        doc.frame_current = 0
        was = {f: arm_shown(arm, f) for f in range(21)}
        pick(arm, "Up")
        doc.frame_current = frame
        assert edit() == DONE
        assert apart(was[frame], arm_shown(arm, frame)) > .02
        for f in poses:
            assert apart(was[f], arm_shown(arm, f)) < 1e-3, (frame, f, was[f], arm_shown(arm, f), arm_keys(arm))
        assert ops.ed.undo() == DONE

# The body turned till the hand can't reach its pin, by the drag: let go of, nothing jumps, and the arm's own pose on 10, which can't
# be bent for that, stays with the body as it was there
for frame in (8, 13):
    for degrees in (12, 20):
        for inner in (False, True):
            what = (frame, degrees, inner)
            arm = scene(inner)
            for by, at in ((-.12, 5), (-.05, 16)):
                turn("Body", "Hips", by, at)
            turn(arm, "Fore", -.06, 10)
            was = {f: arm_shown(arm, f) for f in (10, 16, 20)}
            pick("Body", "Hips")
            doc.frame_current = frame
            hand, seen = ends(arm, "Hand")[1], []
            assert oanim.wm.bone_rotate_drag((degrees / 2, degrees), during=lambda _: seen.append([ends(arm, n) for n in ("Up", "Fore", "Hand")]))
            now = [ends(arm, n) for n in ("Up", "Fore", "Hand")]
            assert math.dist(hand, now[2][1]) > .02, (what, "out of reach", hand, now)
            assert max(map(apart, seen[-1], now)) < 2e-3, (what, seen[-1], now)
            for f in was:
                assert apart(was[f][-2:], arm_shown(arm, f)[-2:]) < 1e-3, (what, f, was[f], arm_shown(arm, f), arm_keys(arm))
            assert ops.ed.undo() == DONE
            assert all(apart(was[f], arm_shown(arm, f)) < 1e-5 for f in was), what

# --- With Auto-Freeze Keys off nothing is held: the arm is keyed on frame 8 alone, and the hand stays on its pin by its path
arm = scene()
turn("Body", "Hips", -.05, 12)
doc.auto_freeze_keys = False
doc.frame_current = 8
pick("Body", "Hips")
assert ops.armature.rotate(angle="-4") == DONE
assert all(set(frames) <= {0, 8} for frames in arm_keys(arm).values()), arm_keys(arm)
for f in (8, 10, 12, 16):
    doc.frame_current = f
    assert off_pin(arm) < 1e-3, f

# --- Without a pin the poses are held by the bones' own angles, as ever
arm = scene()
assert ops.armature.ik_pin_set(bone="Hand", type="IK_END", to="") == DONE
turn("Body", "Hips", -.05, 12)
was = arm_shown(arm, 12)
doc.frame_current = 8
pick(arm, "Fore")
assert ops.armature.rotate(angle="20") == DONE
assert apart(was, arm_shown(arm, 12)) < 1e-4 and arm_keys(arm) == {"Up": [], "Fore": [0, 8, 12], "Hand": []}, arm_keys(arm)

print("pinned hand, later poses: ok")
