"""R turns the picked bones the way the mouse goes round them on the canvas in a bone layer turned over too (scaled
by less than 0, or in a group that is), by the operator and by the drag; bones picked in a bone layer and one inside
it, each its own way.

Run with:  OpenAnimate --background --python tests/test_rotate_flipped_layer.py
"""

import math

import oanim

ops, doc, layers, wm = oanim.ops, oanim.data.document, oanim.data.layers, oanim.wm
FIN = {'FINISHED'}


def named(name):
    return next(l for l in layers.all() if l.name == name)


def bone(name, layer="Rig"):
    return next(b for b in named(layer).bones if b["name"] == name)


def look(frame):
    """Go to `frame`, everything there worked out again."""
    doc.frame_current = frame + 1
    doc.frame_current = frame


def add(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]),
                                 tail_y=repr(tail[1]), parent=parent) == FIN
    ops.armature.select_none()


def pick(*names, layer="Rig"):
    layers.active = named(layer)
    ops.armature.select_none()
    for name in names:
        named(layer).select_bone(name, extend=True)


def new_rig(name="Rig"):
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = name


def rig():
    """A body, an arm on it and a hand connected to the arm."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0
    new_rig()
    add("Body", (0, -1), (0, -0.5))
    add("Arm", (0, 0), (0.8, 0.2), "Body")
    add("Hand", (0.8, 0.2), (1.2, 0.6), "Arm")
    assert ops.armature.bone_relations_set(bone="Hand", connected="1") == FIN


def mirrored(p):
    return -p[0], p[1]


def on_page(layer, name):
    l, b = named(layer), bone(name, layer)
    return [l.to_document(b[end]) for end in ("head", "tail")]


def way(layer, name):
    head, tail = on_page(layer, name)
    return math.atan2(tail[1] - head[1], tail[0] - head[0])


def turn(degrees, drag):
    if drag:
        wm.bone_rotate_drag([degrees * i / 4 for i in range(1, 5)])
    else:
        assert ops.armature.rotate(angle=repr(degrees)) == FIN


for over in ("nothing", "layer", "group"):
    for frame in (0, 12):
        for drag in (False, True):
            what = (over, "turned over, on frame", frame, "dragged" if drag else "the operator")
            rig()
            if over == "layer":
                named("Rig").scale_x = -1
            if over == "group":
                layers.active = named("Rig")
                assert ops.layer.group() == FIN
                next(l for l in layers.all() if l.type == "GROUP").scale_x = -1
            look(frame)
            pick("Arm")
            was = way("Rig", "Arm")
            turn(30, drag)
            look(frame)
            got = math.degrees(math.remainder(way("Rig", "Arm") - was, 2 * math.pi))
            assert abs(got - 30) < 0.05, (what, got)

# Bones picked in a bone layer and in one inside it that is turned over: each the way the mouse goes.
for drag in (False, True):
    rig()
    new_rig("Inner")
    add("Tail", (0.2, -1), (0.6, -1.4))
    assert ops.layer.move_to_group(group=str(named("Rig").id)) == FIN
    named("Inner").scale_x = -1
    look(12)
    layers.active = named("Rig")
    ops.armature.select_none()
    named("Inner").select_bone("Tail", extend=True)
    named("Rig").select_bone("Arm", extend=True)
    layers.active = named("Rig")
    was = [way("Rig", "Arm"), way("Inner", "Tail")]
    turn(30, drag)
    look(12)
    got = [math.degrees(math.remainder(b - a, 2 * math.pi))
           for a, b in zip(was, (way("Rig", "Arm"), way("Inner", "Tail")))]
    assert all(abs(g - 30) < 0.05 for g in got), ("two bone layers", "dragged" if drag else "the operator", got)

print("OK: R turns bones the way the mouse goes in a bone layer turned over")
