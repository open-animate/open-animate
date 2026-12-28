"""A pinned hand with Keep Angle as the body around it is moved, turned or cleared, or its IK Base dragged: a hand in a bone group of its
own goes on pointing as one of the arm's own bones does, at any size of turn, on the other side with Mirror X too, keyed or not. And an
arm in a bone group inside stays on its pin as the IK Base it hangs from is dragged.

Run with:  OpenAnimate --background --python tests/test_ik_keep_angle_body_moved.py
"""
import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}


def named(name):
    return next(l for l in layers.all() if l.name == name)


def bone_layer(name, into=""):
    assert ops.layer.new_bone() == DONE
    layers.active.name = name
    if into and (layers.active.parent is None or layers.active.parent.name != into):
        assert ops.layer.move_to_group(group=str(named(into).id)) == DONE


def add(layer, name, head, tail, parent="", outer=""):
    layers.active = named(layer)
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent="" if outer else parent) == DONE
    if outer:
        assert ops.armature.bone_parent_set(bone=name, parent=parent, parent_layer=str(named(outer).id)) == DONE
    ops.armature.select_none()


def rig(inside, how):
    """A body and two arms, each hand pinned by its forearm's IK End. `inside`: the hands in a bone layer of their own."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.frame_current = True, 0
    bone_layer("Arm")
    own = "Hand" if inside else "Arm"
    if inside:
        bone_layer("Hand", "Arm")
    add("Arm", "body", (-.0, -.4), (0, .4))
    for s, k in (("_L", 1), ("_R", -1)):
        add("Arm", "up" + s, (.1 * k, .5), (.7 * k, .8), "body")
        add("Arm", "fore" + s, (.7 * k, .8), (1.2 * k, .4), "up" + s)
        add(own, "hand" + s, (1.2 * k, .4), (1.6 * k, .3), "fore" + s, "Arm" if inside else "")
    layers.active = named("Arm")
    assert ops.armature.ik_base_add(bone="body") == DONE
    for s in ("_L", "_R"):
        assert ops.armature.ik_end_add(bone="fore" + s) == DONE
        assert ops.armature.ik_pin_set(bone="fore" + s, type="IK_END", to="SCENE") == DONE
        if "loose" in how:
            i = next(k for k, c in enumerate(named("Arm").bone_constraints("fore" + s)) if c["type"] == "IK_END")
            named("Arm").bone_constraint_set("fore" + s, i, keep_angle=False)
        if "independent" in how:
            layers.active = named(own)
            assert ops.armature.constraint_add(bone="hand" + s, type="INDEPENDENT_ANGLE") == DONE
            layers.active = named("Arm")
    for l in layers.all():
        if l.type == "BONE":
            ops.layer.mirror_x_set(layer=str(l.id), on="1" if "mirror" in how else "0")
    if "over" in how:
        doc.frame_current = 1
        named("Arm").bone_set("body", scale=(-1.0, 1.0))
    doc.frame_current = 6
    if "posed" in how:
        named("Arm").bone_set("body", angle=bone("body")[1]["angle"] + .2)
    doc.frame_current = 10
    layers.active = named("Arm")
    ops.armature.select_none()
    named("Arm").select_bone("body")


def bone(name):
    return next((l, b) for l in layers.all() if l.type == "BONE" for b in l.bones if b["name"] == name)


def hands():
    out = []
    for name in ("hand_L", "hand_R"):
        layer, b = bone(name)
        (x, y), (X, Y) = [layer.to_document(b[e][:2]) for e in ("head", "tail")]
        out.append((x, y, math.atan2(Y - y, X - x)))
    return out


def up_drag():
    named("Arm").select_bone("up_L")
    (x, y) = bone("up_L")[1]["head"][:2]
    return ops.armature.bone_drag(bone="up_L", part="HEAD", x=str(x), y=str(y), to_x=str(x - .1), to_y=str(y - .2), stretch="0")


EDITS = {
    "IK Base dragged": lambda: ops.armature.ik_drag(bone="body", type="IK_BASE", x="0.1", y="0.25"),
    "IK End dragged": lambda: ops.armature.ik_drag(bone="fore_L", type="IK_END", x="1.0", y="0.2"),
    "moved": lambda: ops.armature.translate(move_x=".1", move_y="-.12", without_children="0"),
    "turned": lambda: ops.armature.rotate(angle="15", without_children="0"),
    "scaled": lambda: ops.armature.resize(scale="1.1", without_children="0"),
    "moved alone": lambda: ops.armature.translate(move_x=".1", move_y="-.12", without_children="1"),
    "turned alone": lambda: ops.armature.rotate(angle="15", without_children="1"),
    "by the box": lambda: ops.armature.transform(angle="12", move_x=".05"),
    "cleared": lambda: ops.armature.clear_rotation(without_children="0"),
    "shoulder dragged": up_drag,
}
for how in ("", "posed", "mirror", "over", "loose", "independent", "posed mirror"):
    for keyed in (True, False):
        turned = 0.0
        for name, edit in EDITS.items():
            if name == "cleared" and "posed" not in how:
                continue
            ways = []
            for inside in (False, True):
                rig(inside, how)
                was = hands()
                doc.auto_key = keyed
                assert edit() in (DONE, {"CANCELLED"}), (how, name)
                ways.append(hands())
                doc.auto_key = True
            for (x, y, way), (X, Y, Way), (_, _, before) in zip(*ways, was):
                off = abs(math.remainder(way - Way, 2 * math.pi))
                assert off < 5e-3 and math.dist((x, y), (X, Y)) < 2e-3, (how, "keyed" if keyed else "not keyed", name, math.degrees(off),
                                                                         math.dist((x, y), (X, Y)))
                turned = max(turned, abs(math.remainder(way - before, 2 * math.pi)))
                if name in ("IK Base dragged", "IK End dragged", "moved") and how in ("", "posed", "mirror"):
                    assert abs(math.remainder(Way - before, 2 * math.pi)) < 5e-3, (how, name, "keeps its angle")
        assert "loose" not in how or turned > .1, "without Keep Angle the hands turn"

# The hands' bone layer turned round and over: they keep their angle there too.
for name in ("IK Base dragged", "IK End dragged", "moved", "shoulder dragged"):
    rig(True, "")
    doc.frame_current = 0
    named("Hand").rotation = 40.0
    named("Hand").scale_x = -1.0
    doc.frame_current = 10
    layers.active = named("Arm")
    was = hands()
    assert EDITS[name]() == DONE
    for (x, y, way), (X, Y, Way) in zip(was, hands()):
        assert abs(math.remainder(way - Way, 2 * math.pi)) < 5e-3, ("turned over", name, math.degrees(way), math.degrees(Way))

# An arm in a bone layer inside, hung from the bone whose IK Base is dragged: its hand stays on its pin.
for keyed in (True, False):
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.frame_current = True, 0
    bone_layer("Arm")
    bone_layer("In", "Arm")
    add("Arm", "body", (0, -.4), (0, .4))
    add("In", "up_L", (.1, .5), (.7, .8), "body", "Arm")
    add("In", "hand_L", (.7, .8), (1.2, .4), "up_L")
    add("In", "hand_R", (1.2, .4), (1.4, .4), "hand_L")
    assert ops.armature.ik_end_add(bone="hand_L") == DONE
    assert ops.armature.ik_pin_set(bone="hand_L", type="IK_END", to="SCENE") == DONE
    layers.active = named("Arm")
    assert ops.armature.ik_base_add(bone="body") == DONE
    doc.frame_current = 10
    was = hands()[1]
    doc.auto_key = keyed
    assert EDITS["IK Base dragged"]() == DONE
    now = hands()[1]
    assert math.dist(was[:2], now[:2]) < 1e-3 and abs(math.remainder(was[2] - now[2], 2 * math.pi)) < 5e-3, (keyed, was, now)
    doc.auto_key = True

print("ik keep angle body moved: ok")
