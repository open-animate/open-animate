"""Bone Follows Selection moves the bone, not the drawings: those on bones of a bone layer inside that hang from it stay where they show on
every keyed frame too, as those of its own bone layer do. The bones hung from it go along with it, or stay with Move
Children off.

Run with:  OpenAnimate --background --python tests/test_bone_follow_hung.py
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


FRAMES, NAMES = (5, 9, 12), ("White", "Pupil", "Glint", "Lash")
HUNG = (("In", "pup"), ("In", "glint"), ("In", "lash"), ("Body", "lid"))


def look():
    out = {}
    for f in FRAMES:
        doc.frame_current = f
        out[f] = ({n: corners(n) for n in NAMES},
                  {b: [tuple(named(l).to_document(bone(l, b)[e])) for e in ("head", "tail")] for l, b in HUNG})
    return out


for deform in ("LAYER", "POINTS"):
    for children in ("1", "0"):
        new(inside=True)
        add("Body", "head", (0, -.3), (0, .7))
        add("Body", "eye", (.3, .2), (.6, .2), "head")
        add("Body", "lid", (.4, .4), (.6, .4), "eye")
        add("In", "pup", (.45, .2), (.45, .5), hung="eye")
        add("In", "glint", (.45, .5), (.6, .5), parent="pup")
        add("In", "lash", (.6, .4), (.8, .5), hung="lid")
        square("Body", "White", .2, .05, .4, "eye")
        square("In", "Pupil", .4, .2, .1, "pup", deform)
        square("In", "Glint", .5, .5, .05, "glint", deform)
        square("In", "Lash", .7, .4, .1, "lash", deform)
        rest = corners("White")
        for frame, (dx, dy) in ((5, (.3, .1)), (12, (-.2, .25))):
            doc.frame_current = frame
            for i, (x, y) in enumerate(rest):
                named("White").place_point(i, (x + dx, y + dy))
        doc.frame_current = 9
        # (Keyed on a frame of its own, which the bone is keyed on too for it to stay there.)
        named("Glint").place_point(0, (.55, .55))
        was = look()
        layers.active = named("White")
        assert ops.layer.bone_follow_selection(move_children=children) == FIN
        now = look()
        for f in FRAMES:
            for n in NAMES:
                assert apart(was[f][0][n], now[f][0][n]) < 2e-3, (deform, children, f, n, apart(was[f][0][n], now[f][0][n]))
            for _, b in HUNG:
                off = apart(was[f][1][b], now[f][1][b])
                if f != 9:
                    assert (off > .05) if children == "1" else (off < 2e-3), (deform, children, f, b, off)
print("ok")
