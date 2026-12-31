"""Move Only Bones on a posed frame leaves the drawings of the bone layers inside, whose bones hang from the bones moved, where they
are, as it does those of the same bone layer: moved, turned, sized, a tip dragged, brought to the cursor or cleared. One in a
bone layer inside another too, bent by its bone's points and following it whole.

Run with:  OpenAnimate --background --python tests/test_only_bones_hung.py
"""
import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
A = ops.armature
FIN = {"FINISHED"}


def named(name):
    return next(l for l in layers.all() if l.name == name)


def bone(layer, name):
    return next(b for b in named(layer).bones if b["name"] == name)


def add(layer, name, head, tail, parent="", hung=""):
    layers.active = named(layer)
    assert A.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]), tail_y=repr(tail[1]),
                      parent=parent) == FIN
    A.select_none()
    if hung:
        assert A.bone_parent_set(bone=name, parent=hung, parent_layer=str(named("Body").id)) == FIN


def new(inside=False):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0
    doc.frame_end = 20
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Body"
    if inside:
        assert ops.layer.new_bone() == FIN
        layers.active.name = "In"
        if layers.active.parent is None:
            assert ops.layer.move_to_group(group=str(named("Body").id)) == FIN


def square(group, name, x, y, size, on, deform="LAYER"):
    layers.active = named(group)
    assert ops.layer.new() == FIN
    layers.active.name = name
    if layers.active.parent is None or layers.active.parent.id != named(group).id:
        assert ops.layer.move_to_group(group=str(named(group).id)) == FIN
    named(name).add_curve([(x, y), (x + size, y), (x + size, y + size), (x, y + size)])
    layers.active = named(name)
    assert ops.layer.parent_bone_set(bone=on, deform=deform) == FIN


def corners(name):
    return [tuple(p[:2]) for p in named(name).shown()[0]]


def apart(a, b):
    return max(math.dist(p, q) for p, q in zip(a, b))


def tip_drag():
    x, y = bone("Body", "chest")["tail"][:2]
    return A.bone_drag(bone="chest", part="TIP", x=repr(x), y=repr(y), to_x=repr(x + .3), to_y=repr(y), only_bones="1")


def to_cursor():
    oanim.wm.set_cursor((.4, .4))
    return ops.view.snap_selected_to_cursor(only_bones="1")


EDITS = {
    "G": lambda: A.translate(move_x=".2", move_y=".1", only_bones="1"),
    "R": lambda: A.rotate(angle="25", only_bones="1"),
    "S": lambda: A.resize(scale="1.3", only_bones="1"),
    "tip drag": tip_drag,
    "to the cursor": to_cursor,
    "clear": lambda: A.clear_rotation(only_bones="1"),
    "box": lambda: A.transform(angle="25", origin_x="0", origin_y="0", only_bones="1"),
}
DRAWINGS = ("Own", "Arm", "Hand", "Ring")
for deform in ("LAYER", "POINTS"):
    for name, edit in EDITS.items():
        new(inside=True)
        layers.active = named("In")
        assert ops.layer.new_bone() == FIN
        layers.active.name = "Deep"
        if layers.active.parent.id != named("In").id:
            assert ops.layer.move_to_group(group=str(named("In").id)) == FIN
        add("Body", "chest", (0, -.3), (0, .7))
        add("In", "arm", (.3, .6), (.9, .4), hung="chest")
        add("In", "hand", (.9, .4), (1.2, .4), parent="arm")
        add("Deep", "ring", (.5, .1), (.8, .1), hung="chest")
        square("Body", "Own", -.2, 0, .4, "chest", deform)
        square("In", "Arm", .4, .4, .2, "arm", deform)
        square("In", "Hand", 1., .3, .2, "hand", deform)
        square("Deep", "Ring", .6, 0, .2, "ring", deform)
        doc.frame_current = 5
        named("Body").bone_set("chest", angle=bone("Body", "chest")["angle"] + .4)
        doc.frame_current = 0
        doc.frame_current = 5
        layers.active = named("Body")
        A.select_none()
        named("Body").select_bone("chest")
        was = {d: corners(d) for d in DRAWINGS}
        chest, arm = bone("Body", "chest")["tail"], bone("In", "arm")["tail"]
        assert edit() == FIN, name
        assert math.dist(chest[:2], bone("Body", "chest")["tail"][:2]) > .05, name
        for when in ("now", "later"):
            for d in DRAWINGS:
                assert apart(was[d], corners(d)) < 2e-3, (deform, name, when, d, apart(was[d], corners(d)))
            doc.frame_current = 0
            doc.frame_current = 5
        if name != "box":
            # (The bone itself goes along; the box leaves it.)
            assert math.dist(arm[:2], bone("In", "arm")["tail"][:2]) > .05, name
print("ok")
