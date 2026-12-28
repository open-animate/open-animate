"""In Edit (frame 0), moving a bone leaves the bones hung from it in bone layers inside where they are, as it leaves the children in
its own bone layer: moved, turned, resized, with the box, by its tip alone, snapped, with Mirror X and with Keep Poses. What is picked
with it goes along, whichever bones hang between them, as in one bone layer: carried by a move or a turn, resized about one middle.

Run with:  OpenAnimate --background --python tests/test_edit_hung_children_stay.py
"""
import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}
SIDES = (("_L", 1), ("_R", -1))


def named(name):
    return next(l for l in layers.all() if l.name == name)


def bone_layer(name, into=None):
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


def rig(inside):
    """Two arms, their hands and fingers in the arms' bone layer or each in one inside; keyed on frame 10."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.frame_current = True, 0
    bone_layer("Arm")
    hand_in, finger_in = ("Hand", "Finger") if inside else ("Arm", "Arm")
    if inside:
        bone_layer("Hand", "Arm")
        bone_layer("Finger", "Hand")
    for s, k in SIDES:
        add("Arm", "Up" + s, (.3 * k, 1), (.9 * k, .6))
        add(hand_in, "Hand" + s, (1 * k, .5), (1.3 * k, .2), "Up" + s, "Arm" if inside else "")
        add(finger_in, "Finger" + s, (1.4 * k, .2), (1.6 * k, 0), "Hand" + s, "Hand" if inside else "")
    doc.frame_current = 10
    named("Arm").bone_set("Up_L", angle=turn_of("Up_L") + .5)
    named(hand_in).bone_set("Hand_L", angle=turn_of("Hand_L") - .4)
    doc.frame_current = 0


def bones():
    return {b["name"]: (l, b) for l in layers.all() if l.type == "BONE" for b in l.bones}


def turn_of(name):
    return bones()[name][1]["angle"]


def shown(frame=0):
    doc.frame_current = frame
    out = {n: [tuple(l.to_document(b["head"][:2])), tuple(l.to_document(b["tail"][:2]))] for n, (l, b) in bones().items()}
    doc.frame_current = 0
    return out


def apart(a, b, names=None):
    return max(math.dist(p, q) for n in names or a for p, q in zip(a[n], b[n]))


def pick(*names):
    for l in layers.all():
        if l.type == "BONE":
            layers.active = l
            ops.armature.select_none()
    for n in names:
        bones()[n][0].select_bone(n, extend=True)
    layers.active = named("Arm")


EDITS = {
    "moved": lambda **more: ops.armature.translate(move_x=".2", move_y=".1", **more),
    "turned": lambda **more: ops.armature.rotate(angle="25", **more),
    "resized": lambda **more: ops.armature.resize(scale="1.4", **more),
    "with the box": lambda **more: ops.armature.transform(scale_x="1.3", scale_y=".8", angle="15", move_x=".1", **more),
}

for how, edit in EDITS.items():
    for mirror in ("0", "1"):
        for keep_poses in (False, True):
            ways = {}
            for inside in (False, True):
                rig(inside)
                for l in layers.all():
                    if l.type == "BONE":
                        assert ops.layer.mirror_x_set(layer=str(l.id), on=mirror) in (DONE, {"CANCELLED"})
                was, posed = shown(), shown(10)
                pick("Up_L")
                assert edit(keep_poses=str(int(keep_poses))) == DONE, how
                now = shown()
                what = (how, "mirror", mirror, "keep poses", keep_poses, "inside", inside)
                assert apart(was, now, ["Up_L"]) > .05, what
                rest = ["Hand_L", "Finger_L", "Hand_R", "Finger_R"] + ([] if mirror == "1" else ["Up_R"])
                assert apart(was, now, rest) < 1e-4, (what, "stays", apart(was, now, rest))
                ways[inside] = (now, shown(10))
                assert ops.ed.undo() == DONE
                assert apart(was, shown()) < 1e-4 and apart(posed, shown(10)) < 1e-4, (what, "undone")
            for a, b in zip(ways[False], ways[True]):
                assert apart(a, b) < 1e-3, (how, mirror, keep_poses, "as in its own bone layer", apart(a, b))

# By its tip alone.
for inside in (False, True):
    rig(inside)
    was = shown()
    pick()
    named("Arm").select_bone("Up_L", part="TAIL")
    assert ops.armature.translate(move_x=".2", move_y="-.1") == DONE
    now = shown()
    assert math.dist(now["Up_L"][0], was["Up_L"][0]) < 1e-5 and math.dist(now["Up_L"][1], was["Up_L"][1]) > .2, inside
    assert apart(was, now, ["Hand_L", "Finger_L"]) < 1e-4, (inside, "by its tip")

# What is picked with it goes along; what hangs from that stays.
for inside in (False, True):
    rig(inside)
    was = shown()
    pick("Up_L", "Hand_L")
    assert ops.armature.translate(move_x=".2", move_y=".1") == DONE
    now = shown()
    moved = {n: [(x + .2, y + .1) for x, y in was[n]] for n in ("Up_L", "Hand_L")}
    assert apart(moved, now, ["Up_L", "Hand_L"]) < 1e-4, (inside, "picked, it goes along", apart(moved, now, ["Up_L", "Hand_L"]))
    assert apart(was, now, ["Finger_L"]) < 1e-4, (inside, "what hangs from it stays")



# Bones picked in the body and further down in bone layers inside, with others between them not picked.
def spine(where, turned=False):
    """A body and two arms: `where` their upper arms and hands are, "one" bone layer or "inside", each in one in the other."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.frame_current = True, 0
    bone_layer("Arm")
    up_in, hand_in = ("Up", "Hand") if where == "inside" else ("Arm", "Arm")
    if where == "inside":
        bone_layer("Up", "Arm")
        bone_layer("Hand", "Up")
        if turned:
            named("Up").rotation = 40.0
            named("Up").scale_x = -1.0
    add("Arm", "hips", (0, -.6), (0, 0))
    add("Arm", "chest", (0, 0), (0, .6), "hips")
    for s, k in SIDES:
        for layer, name, a, b, parent, outer in ((up_in, "Up", (.3, .7), (.9, .9), "chest", "Arm"),
                                                 (hand_in, "Hand", (1, .9), (1.4, .7), "Up" + s, "Up")):
            add(layer, name + s, *((x * k, y) for x, y in (a, b)), parent,
                outer if where == "inside" else "")
    for l in layers.all():
        if l.type == "BONE":
            ops.layer.mirror_x_set(layer=str(l.id), on="0")


PICKS = ((("hips", "BONE"), ("Up_L", "BONE")), (("chest", "BONE"), ("Up_L", "BONE")), (("chest", "TAIL"), ("Up_L", "BONE")),
         (("chest", "HEAD"), ("Up_L", "BONE")), (("hips", "BONE"), ("Hand_L", "BONE")), (("Up_L", "BONE"), ("Hand_L", "TAIL")),
         (("hips", "BONE"), ("chest", "BONE"), ("Up_L", "BONE"), ("Hand_L", "BONE")))
for picks in PICKS:
    for how in ("moved", "turned", "resized"):
        for mirror in ("0", "1"):
            ways = {}
            for where in ("one", "inside"):
                spine(where)
                for l in layers.all():
                    if l.type == "BONE":
                        ops.layer.mirror_x_set(layer=str(l.id), on=mirror)
                was = shown()
                pick()
                for name, part in picks:
                    bones()[name][0].select_bone(name, extend=True, part=part)
                layers.active = named("Arm")
                assert EDITS[how]() == DONE
                ways[where] = shown()
                assert apart(was, ways[where]) > .05
            assert apart(ways["one"], ways["inside"]) < 1e-3, (picks, how, "mirror", mirror, apart(ways["one"], ways["inside"]))

# Posing, a hand picked with the hips is carried by them through an arm that isn't picked: turned once, not twice.
ways = {}
for where in ("one", "inside"):
    spine(where)
    doc.frame_current = 10
    pick("hips", "Hand_L")
    assert ops.armature.rotate(angle="25", without_children="0") == DONE
    ways[where] = shown(10)
assert apart(ways["one"], ways["inside"]) < 1e-3, ("posing", apart(ways["one"], ways["inside"]))

# In a bone layer turned over and round, a move is as far for all, and the rest stays.
for names in (("hips", "Up_L"), ("hips", "Hand_L"), ("chest", "Up_L", "Hand_L")):
    spine("inside", turned=True)
    was = shown()
    pick(*names)
    assert EDITS["moved"]() == DONE
    now = shown()
    for n in names:
        assert apart({n: [(x + .2, y + .1) for x, y in was[n]]}, now, [n]) < 1e-3, (names, n, was[n], now[n])
    still = [n for n in ("hips", "Up_L", "Hand_L", "Up_R", "Hand_R") if n not in names]
    assert apart(was, now, still) < 1e-3, (names, "the rest stays", apart(was, now, still))

print("edit hung children stay: ok")
