"""Mirror X with pinned hands: moving one shoulder moves the other, and the arm that hangs from that one is held on its pin too.

Run with:  OpenAnimate --background --python tests/test_pinned_hand_mirror_x.py

The other side was given this side's arm as it was bent to hold its own hand, over an arm posed another way or pinned where this
one isn't: its hand went off the pin. A hand moved itself is still mirrored, pinned or not.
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


def ends(layer, name):
    b = next(b for b in layers[layer].bones if b["name"] == name)
    return [layers[layer].to_document(b[e][:2]) for e in ("head", "tail")]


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


def scene(pins, inner, bends, frame, auto):
    """A spine, two shoulders and two arms, the arms in a bone layer inside when `inner`; the hands of `pins` pinned."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key = True
    doc.frame_current = 0
    ops.layer.select_none()
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Body"
    bone("Body", "Spine", (0, -.6), (0, .6))
    for s, q in (("L", 1), ("R", -1)):
        bone("Body", "Clav_" + s, (q * .1, .6), (q * .4, .7), "Spine")
    arm = "Body"
    if inner:
        arm = "Arm"
        layers.active = layers["Body"]
        assert ops.layer.new_bone() == DONE
        layers.active.name = arm
        if layers[arm].parent is None:
            assert ops.layer.move_to_group(group=str(layers["Body"].id)) == DONE
    for s, q in (("L", 1), ("R", -1)):
        bone(arm, "Up_" + s, (q * .4, .7), (q * 1.1, .9), "" if inner else "Clav_" + s)
        if inner:
            assert ops.armature.bone_parent_set(bone="Up_" + s, parent="Clav_" + s, parent_layer=str(layers["Body"].id)) == DONE
        bone(arm, "Fore_" + s, (q * 1.1, .9), (q * 1.7, .6), "Up_" + s)
        bone(arm, "Hand_" + s, (q * 1.7, .6), (q * 2.0, .65), "Fore_" + s)
        if s in pins:
            layers.active = layers[arm]
            assert inner or ops.armature.ik_base_add(bone="Clav_" + s) == DONE
            assert ops.armature.ik_end_add(bone="Hand_" + s) == DONE
            assert ops.armature.ik_pin_set(bone="Hand_" + s, type="IK_END", to="SCENE") == DONE
    for name in {"Body", arm}:
        assert ops.layer.mirror_x_set(layer=str(layers[name].id), on="1") == DONE
    for name, by, at in bends:
        turn(arm, name, by, at)
    doc.frame_current = 0
    doc.frame_current = frame
    doc.auto_key = auto
    return arm


ALIKE = (("Fore_L", .3, 5), ("Fore_R", -.3, 5))
UNLIKE = (("Fore_R", .35, 5), ("Up_R", -.2, 5))
STEPS = (("translate", {"move_x": ".05", "move_y": ".04"}), ("rotate", {"angle": "7"}), ("resize", {"scale": "1.1"}),
         ("transform", {"angle": "7", "origin_x": ".1", "origin_y": ".6"}), ("bone_drag", {"part": "TIP"}),
         ("bone_drag", {"part": "TIP", "stretch": "1"}), ("bone_drag", {"part": "HEAD", "stretch": "1"}))

# --- One shoulder moved, the other goes along turned over, and every pinned hand stays, whichever side it is on and however the
# arms are posed; one undo takes it all back
for auto in (True, False):
    for inner in (False, True):
        for pins in ("LR", "R"):
            for bends in ((), ALIKE, UNLIKE):
                for op, options in STEPS:
                    for alone in ("0", "1"):
                        for frame in (5, 16):
                            what = (auto, inner, pins, bends, op, options, alone, frame)
                            arm = scene(pins, inner, bends, frame, auto)
                            hands = {s: ends(arm, "Hand_" + s)[0] for s in pins}
                            start, more = ends("Body", "Clav_R"), dict(options)
                            if op != "transform":
                                more["without_children"] = alone
                            if op == "bone_drag":
                                x, y = ends("Body", "Clav_L")[options["part"] == "TIP"]
                                more.update(bone="Clav_L", x=str(x), y=str(y), to_x=str(x + .05), to_y=str(y + .05))
                            pick("Body", "Clav_L")
                            assert getattr(ops.armature, op)(**more) == DONE, what
                            left, right = ends("Body", "Clav_L"), ends("Body", "Clav_R")
                            assert max(math.dist((-p[0], p[1]), q) for p, q in zip(left, right)) < 1e-3, (what, left, right)
                            assert max(math.dist(p, q) for p, q in zip(start, right)) > 5e-3, ("the other side moves", what)
                            for s, place in hands.items():
                                shown = ends(arm, "Hand_" + s)[0]
                                assert math.dist(place, shown) < 1e-3, (what, s, place, shown)
                            assert ops.ed.undo() == DONE
                            assert max(math.dist(p, q) for p, q in zip(start, ends("Body", "Clav_R"))) < 1e-4, what
                            for s, place in hands.items():
                                assert math.dist(place, ends(arm, "Hand_" + s)[0]) < 1e-4, (what, s)

# (Off, the arm of the shoulder that isn't moved has nothing to hold: it gets no key.)
for op, options in STEPS:
    arm = scene("LR", True, ALIKE, 8, True)
    for name in ("Body", arm):
        assert ops.layer.mirror_x_set(layer=str(layers[name].id), on="0") == DONE
    pick("Body", "Clav_L")
    x, y = ends("Body", "Clav_L")[options.get("part") == "TIP"]
    more = dict(options, bone="Clav_L", x=str(x), y=str(y), to_x=str(x + .05), to_y=str(y + .05)) if op == "bone_drag" else options
    assert getattr(ops.armature, op)(**more) == DONE
    for part in ("Up_R", "Fore_R", "Hand_R"):
        keys = [k["frame"] for k in layers[arm].keyframes(f'bones["{part}"].angle')]
        assert 8 not in keys, (op, options, part, keys)

# --- While it is dragged too
for inner in (False, True):
    for bends in ((), UNLIKE):
        arm = scene("LR", inner, bends, 8, True)
        hands, seen = {s: ends(arm, "Hand_" + s)[0] for s in "LR"}, []
        pick("Body", "Clav_L")
        assert oanim.wm.bone_rotate_drag((2, 6, 4), during=lambda degrees: seen.append(
            max(math.dist(place, ends(arm, "Hand_" + s)[0]) for s, place in hands.items())))
        assert len(seen) == 3 and max(seen) < 1e-3, (inner, bends, seen)

# --- A hand moved itself, its arm turned: the other side does as this one, its arm pinned or not
for pins in ("", "LR"):
    for name in ("Up_L", "Hand_L"):
        arm = scene(pins, False, (), 8, True)
        pick(arm, name)
        assert ops.armature.rotate(angle="9") == DONE
        for part in ("Up_", "Fore_", "Hand_"):
            for p, q in zip(ends(arm, part + "L"), ends(arm, part + "R")):
                assert math.dist((-p[0], p[1]), q) < 1e-3, (pins, name, part, p, q)

# --- Only the hand moved, its arm where its pin had it: the other arm, posed apart as the body leans, moves its hand alone
for inner in (False, True):
    for pins in ("L", "R", "LR"):
        for op, options in (("resize", {"scale": "1.1"}), ("rotate", {"angle": "9"})):
            arm = scene(pins, inner, (("Fore_L", -.05, 16),), 8, True)
            turn("Body", "Spine", .12, 16)
            doc.frame_current = 0
            doc.frame_current = 8
            was = {name: ends(arm, name) for name in ("Up_L", "Fore_L", "Up_R", "Fore_R", "Hand_R")}
            pick(arm, "Hand_L")
            assert getattr(ops.armature, op)(**options) == DONE
            for name in ("Up_L", "Fore_L", "Up_R", "Fore_R"):
                assert max(map(math.dist, was[name], ends(arm, name))) < 1e-3, (inner, pins, op, name, was[name], ends(arm, name))
            assert math.dist(was["Hand_R"][1], ends(arm, "Hand_R")[1]) > .01, (inner, pins, op, "the other hand goes along")

# --- An arm its pin turned as the body was moved isn't an edit for the other side: a free arm there keeps its own pose. The spine,
# which has no other side, moves the same with Mirror X on and off
FREE = (("Fore_L", .4, 5), ("Up_L", .3, 5))
for auto in (True, False):
    for inner in (False, True):
        for op, options in (("rotate", {"angle": "5"}), ("translate", {"move_x": "-.05", "move_y": ".03"}), ("resize", {"scale": "1.05"}),
                            ("transform", {"angle": "5", "origin_x": "0", "origin_y": "-.3"}),
                            ("bone_drag", {"bone": "Spine", "part": "TIP", "stretch": "1", "x": "0", "y": ".6", "to_x": "-.06", "to_y": ".65"})):
            for alone in ("0", "1"):
                shown = {}
                for mirror in ("0", "1"):
                    arm = scene("R", inner, FREE, 8, auto)
                    for name in {"Body", arm} if mirror == "0" else ():
                        assert ops.layer.mirror_x_set(layer=str(layers[name].id), on="0") == DONE
                    pick("Body", "Spine")
                    hand = ends(arm, "Hand_R")[0]
                    more = dict(options) if op == "transform" else dict(options, without_children=alone)
                    assert getattr(ops.armature, op)(**more) == DONE
                    assert math.dist(hand, ends(arm, "Hand_R")[0]) < 1e-3, (auto, inner, op, alone, mirror)
                    shown[mirror] = [p for s in "LR" for part in ("Up_", "Fore_", "Hand_") for p in ends(arm, part + s)]
                assert max(map(math.dist, *shown.values())) < 1e-3, (auto, inner, op, alone, shown)

# (Its shoulder moved for the other side's, the free arm goes along with that in the pose it has.)
for op, options in (("rotate", {"angle": "7"}), ("translate", {"move_x": ".05", "move_y": ".04"})):
    arm = scene("R", False, FREE, 8, True)
    pick("Body", "Clav_R")
    was = ends("Body", "Clav_L")[1], ends(arm, "Fore_L")[0], ends(arm, "Hand_L")[1]
    assert getattr(ops.armature, op)(**options) == DONE
    now = ends("Body", "Clav_L")[1], ends(arm, "Fore_L")[0], ends(arm, "Hand_L")[1]
    assert math.dist(was[0], now[0]) > .03, (op, was, now)
    for i, k in ((0, 1), (1, 2), (0, 2)):
        assert abs(math.dist(was[i], was[k]) - math.dist(now[i], now[k])) < 1e-3, (op, was, now)

# --- A bone of the middle moved with one shoulder, or a shoulder that follows the other by a constraint: what both sides' moves
# make together is seen only once they are done, and both hands stay, dragged too (or come as near as the arm reaches)
def further(arm, side, hand):
    """How much further from `hand` the wrist is than the arm has it to be."""
    return math.dist(hand, ends(arm, "Fore_" + side)[1]) - max(0, -spare(arm, side, hand))


def spare(arm, side, hand):
    """How much longer the arm is than `hand` is from its shoulder."""
    up, fore = ends(arm, "Up_" + side), ends(arm, "Fore_" + side)
    return math.dist(*up) + math.dist(*fore) - math.dist(hand, up[0])


reached = 0
for auto in (True, False):
    for inner in (False, True):
        for follows in ("", "Clav_R", "Clav_L"):
            for picked in ((("Spine", "Clav_L"), ("Clav_L", "Spine", "Clav_R")) if not follows else (("Clav_L",), ("Clav_R",))):
                for op, options in STEPS:
                    if op == "bone_drag":
                        continue
                    for alone in ("0", "1"):
                        what = (auto, inner, follows, picked, op, alone)
                        arm = scene("LR", inner, UNLIKE, 8, True)
                        if follows:
                            doc.frame_current = 0
                            layers.active = layers["Body"]
                            assert ops.armature.constraint_add(bone=follows, type="COPY_ROTATION") == DONE
                            layers["Body"].bone_constraint_set(follows, 0, target="Clav_L" if follows == "Clav_R" else "Clav_R",
                                                               influence=.5)
                            doc.frame_current = 8
                        doc.auto_key = auto
                        # (An arm straight before is short of its pin already.)
                        hands = {s: ends(arm, "Hand_" + s)[0] for s in "LR"}
                        hands = {s: hand for s, hand in hands.items() if spare(arm, s, hand) > 1e-3}
                        pick("Body", *picked)
                        was = ends("Body", "Clav_L") + ends("Body", "Clav_R")
                        more = dict(options) if op == "transform" else dict(options, without_children=alone)
                        assert getattr(ops.armature, op)(**more) == DONE
                        assert max(map(math.dist, was, ends("Body", "Clav_L") + ends("Body", "Clav_R"))) > .01, (what, "moved")
                        for s, hand in hands.items():
                            assert further(arm, s, hand) < 2e-3, (what, s, hand, ends(arm, "Hand_" + s)[0])
                            reached += math.dist(hand, ends(arm, "Hand_" + s)[0]) < 1e-3
                        assert ops.ed.undo() == DONE
                        if op == "rotate":
                            seen = []
                            pick("Body", *picked)
                            assert oanim.wm.bone_rotate_drag((3, 7), during=lambda degrees: seen.append(
                                max(further(arm, s, hand) for s, hand in hands.items())))
                            assert max(seen) < 2e-3, (what, "dragged", seen)
assert reached > 200, reached

doc.auto_key = True
print("pinned hand, Mirror X: ok")
