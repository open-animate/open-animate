"""A hand with Independent Angle, left where it is as its forearm is posed: with Move Without Children, by the box, by Clear Rotation, and
as Alt drags the forearm. Its angle takes the forearm's turn out already, so it was turned back once too much, in the arm's own bone
layer and in one of its own. With Mirror X, the other hand stays too, with no
constraint as well.

Run with:  OpenAnimate --background --python tests/test_independent_angle_stays.py
"""
import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}


def named(name):
    return next(l for l in layers.all() if l.name == name)


def add(layer, name, head, tail, parent="", outer=""):
    layers.active = named(layer)
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent="" if outer else parent) == DONE
    if outer:
        assert ops.armature.bone_parent_set(bone=name, parent=parent, parent_layer=str(named(outer).id)) == DONE
    ops.armature.select_none()


def bone(name):
    return next((l, b) for l in layers.all() if l.type == "BONE" for b in l.bones if b["name"] == name)


def rig(inside, influence, over, mirror):
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.frame_current = True, 0
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Arm"
    if inside:
        assert ops.layer.new_bone() == DONE
        layers.active.name = "Hand"
        if layers.active.parent is None or layers.active.parent.name != "Arm":
            assert ops.layer.move_to_group(group=str(named("Arm").id)) == DONE
    own = "Hand" if inside else "Arm"
    for s, k in (("_L", 1), ("_R", -1)):
        add("Arm", "up" + s, (.1 * k, .5), (.7 * k, .8))
        add("Arm", "fore" + s, (.7 * k, .8), (1.2 * k, .4), "up" + s)
        add(own, "hand" + s, (1.2 * k, .4), (1.6 * k, .3), "fore" + s, "Arm" if inside else "")
        layers.active = named(own)
        assert ops.armature.constraint_add(bone="hand" + s, type="INDEPENDENT_ANGLE") == DONE
        named(own).bone_constraint_set("hand" + s, 0, influence=influence or 0.0, enabled=influence is not None)
    for l in layers.all():
        if l.type == "BONE":
            ops.layer.mirror_x_set(layer=str(l.id), on="1" if mirror else "0")
    doc.frame_current = 10
    for s, k in (("_L", 1), ("_R", -1)):
        named("Arm").bone_set("fore" + s, angle=bone("fore" + s)[1]["angle"] + .3 * k, **({"scale": (1.0, -1.0)} if over else {}))
    doc.frame_current = 9
    doc.frame_current = 10
    layers.active = named("Arm")
    ops.armature.select_none()
    named("Arm").select_bone("fore_L")


def hand(name):
    layer, b = bone(name)
    (x, y), (X, Y) = [layer.to_document(b[e][:2]) for e in ("head", "tail")]
    return x, y, math.atan2(Y - y, X - x)


def drag(part):
    def go():
        (x, y), (X, Y) = [bone("fore_L")[1][e][:2] for e in ("head", "tail")]
        a = {"TIP": (X, Y), "HEAD": (x, y), "BODY": ((x + X) / 2, (y + Y) / 2)}[part]
        return ops.armature.bone_drag(bone="fore_L", part=part, x=str(a[0]), y=str(a[1]), to_x=str(a[0] - .1), to_y=str(a[1] + .2),
                                      stretch="1")
    return go


ALONE = {"without_children": "1"}
EDITS = {
    "turned": lambda: ops.armature.rotate(angle="20", **ALONE),
    "scaled": lambda: ops.armature.resize(scale="1.3", **ALONE),
    "moved": lambda: ops.armature.translate(move_x=".1", move_y=".1", **ALONE),
    "by the box": lambda: ops.armature.transform(angle="20", scale_x="1.2", origin_x=".7", origin_y=".8"),
    "rotation cleared": lambda: ops.armature.clear_rotation(**ALONE),
    "Alt, its tip": drag("TIP"),
    "Alt, its head": drag("HEAD"),
}
for inside in (False, True):
    # (None: a plain hand, the constraint off.)
    for influence in (1.0, 0.4, None):
        # (Under a forearm turned over, part of it isn't checked: that part turns the way half a turn round, and jumps there.)
        for over in (False, True) if influence == 1 else (False,):
            for mirror in (False, True):
                for keyed in (True, False):
                    for name, edit in EDITS.items():
                        rig(inside, influence, over, mirror)
                        what = (name, "inside", inside, "influence", influence, "over", over, "mirror", mirror, "keyed", keyed)
                        doc.auto_key = keyed
                        was = {n: hand(n) for n in ("hand_L", "hand_R")}
                        fore = bone("fore_L")[1]["tail"][:2] + bone("fore_L")[1]["head"][:2]
                        assert edit() == DONE, what
                        assert math.dist(fore, bone("fore_L")[1]["tail"][:2] + bone("fore_L")[1]["head"][:2]) > .02, what
                        for n, (x, y, way) in was.items():
                            X, Y, Way = hand(n)
                            off = abs(math.remainder(Way - way, 2 * math.pi))
                            assert off < 5e-3, (what, n, "turned", math.degrees(off))
                            assert math.dist((x, y), (X, Y)) < 2e-3, (what, n, "moved", math.dist((x, y), (X, Y)))
                        doc.auto_key = True

print("independent angle stays: ok")
