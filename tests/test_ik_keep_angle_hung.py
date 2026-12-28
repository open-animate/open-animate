"""An IK End's Keep Angle between its keys: a hand in a bone layer of its own, hung from the forearm, keeps its angle in the scene as one
that is a bone of the arm's own layer does, plain, on a flipped arm, with two IK Ends on the way, and with springs. And where the IK End
is dragged: the hand is turned back and keyed there, in its own bone layer too.

Run with:  OpenAnimate --background --python tests/test_ik_keep_angle_hung.py
"""
import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}


def hand(hung, keep, flip=False, two=False, spring=False, drag="", pin="SCENE"):
    """The hand's angle in the scene on frames 0 to 14. `drag`: by an IK End dragged on frame 10, "keyed" or with Auto Keying off."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.frame_current = True, 0
    assert ops.layer.new_bone() == DONE
    rig = layers.active
    rig.name = "Arm"
    bones = [("hip", (-.4, 0), (0, 0), ""), ("up", (0, 0), (.5, .4), "hip"), ("fore", (.5, .4), (1, 0), "up")]
    if not hung:
        bones.append(("hand", (1, 0), (1.4, 0), "fore"))
    for name, (x, y), (X, Y), parent in bones:
        ops.armature.bone_add(name=name, head_x=str(x), head_y=str(y), tail_x=str(X), tail_y=str(Y), parent=parent)
    own = rig
    if hung:
        assert ops.layer.new_bone() == DONE
        own = layers.active
        own.name = "Hand"
        if own.id not in [c.id for c in rig.children]:
            assert ops.layer.move_to_group(group=str(rig.id)) == DONE
            own = next(l for l in layers.all() if l.name == "Hand")
        ops.armature.bone_add(name="hand", head_x="1", head_y="0", tail_x="1.4", tail_y="0", parent="")
        layers.active = own
        assert ops.armature.bone_parent_set(bone="hand", parent="fore", parent_layer=str(rig.id)) == DONE
    if spring:
        layers.active = own
        assert ops.armature.constraint_add(bone="hand", type="DYNAMICS") == DONE
    layers.active = rig
    for name in ("up", "fore") if two else ("fore",):
        assert ops.armature.ik_end_add(bone=name) == DONE
        if pin:
            assert ops.armature.ik_pin_set(bone=name, type="IK_END", to=pin) == DONE
        if not keep:
            i = next(k for k, c in enumerate(rig.bone_constraints(name)) if c["type"] == "IK_END")
            rig.bone_constraint_set(name, i, keep_angle=False)
    if flip:
        for f in (0, 10):
            doc.frame_current = f if f else 1
            rig.bone_set("hip", scale=(-1.0, 1.0))
    doc.frame_current = 10
    rig.bone_set("up", angle=1.6)
    rig.bone_set("fore", angle=-1.2)

    def way():
        b = next(b for b in own.bones if b["name"] == "hand")
        (x, y), (X, Y) = own.to_document(b["head"][:2]), own.to_document(b["tail"][:2])
        return math.atan2(Y - y, X - x)

    out = []
    if drag:
        doc.frame_current = 9
        doc.frame_current = 10
        doc.auto_key = drag == "keyed"
        x, y = next(b for b in rig.bones if b["name"] == "fore")["tail"][:2]
        was = way()
        assert ops.armature.ik_drag(bone="fore", x=str(x * .8), y=str(y - .25)) == DONE
        if keep:
            assert apart([was], [way()]) < 1e-3, (was, way())
        out.append(way())
        assert (10 in [k["frame"] for k in own.keyframes('bones["hand"].angle')]) == (keep and drag == "keyed"), own.keyframes('bones["hand"].angle')
        doc.auto_key = True
    for f in range(15):
        doc.frame_current = f
        out.append(way())
    return out


def apart(a, b):
    return max(abs(math.remainder(x - y, 2 * math.pi)) for x, y in zip(a, b))


for how in ({}, {"flip": True}, {"two": True}, {"spring": True}):
    kept, loose = hand(False, True, **how), hand(False, False, **how)
    assert apart(kept, loose) > .015, (how, "Keep Angle does nothing here", apart(kept, loose))
    for keep, own in ((True, kept), (False, loose)):
        off = apart(own, hand(True, keep, **how))
        assert off < 1e-3, (how, keep, off)

for how in ({}, {"flip": True}, {"pin": ""}, {"pin": "", "flip": True}):
    for drag in ("keyed", "loose"):
        for keep in (True, False):
            off = apart(hand(False, keep, drag=drag, **how), hand(True, keep, drag=drag, **how))
            assert off < 1e-3, ("dragged", how, drag, keep, off)

print("ik keep angle hung: ok")
