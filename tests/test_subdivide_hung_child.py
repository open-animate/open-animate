"""Subdivide with bones of a bone layer inside hung from the bone: they go to the last piece as the bone's children in its own bone
layer do, but for one that keeps its distance from the lower end, and show where those show on every frame, the bone sized and
turned by keys. One in a bone layer inside another too. What is on the tip shows where it did.

Run with:  OpenAnimate --background --python tests/test_subdivide_hung_child.py
"""
import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
A = ops.armature
FIN = {"FINISHED"}
FRAMES = (0, 3, 5, 8, 12, 16)


def named(name):
    return next(l for l in layers.all() if l.name == name)


def bone(layer, name):
    return next(b for b in named(layer).bones if b["name"] == name)


def add(layer, name, head, tail, parent=""):
    layers.active = named(layer)
    assert A.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]), tail_y=repr(tail[1]),
                      parent=parent) == FIN
    A.select_none()


def inside(name, group):
    assert ops.layer.new_bone() == FIN
    layers.active.name = name
    if layers.active.parent is None or layers.active.parent.id != named(group).id:
        assert ops.layer.move_to_group(group=str(named(group).id)) == FIN


def hang(layer, name, parent):
    layers.active = named(layer)
    assert A.bone_parent_set(bone=name, parent=parent, parent_layer=str(named("Body").id)) == FIN


HUNG = (("In", "Tip"), ("In", "Low"), ("In", "Spread"), ("Deep", "Ring"))
# Each with one like it in the bone's own bone layer.
LIKE = tuple(("Body", n + " own") for _, n in HUNG)


def places():
    out = {}
    for frame in FRAMES:
        doc.frame_current = frame
        out[frame] = {n: tuple(named(l).to_document(bone(l, n)[e])[k] for e in ("head", "tail") for k in (0, 1)) for l, n in HUNG + LIKE}
    return out


for cuts in (1, 3):
    for scale in ((1.0, 1.0), (1.4, 1.4), (1.0, 1.5), (1.3, 0.8)):
        assert ops.wm.read_homefile(confirmed="1") == FIN
        doc.auto_key = True
        doc.frame_current = 0
        assert ops.layer.new_bone() == FIN
        layers.active.name = "Body"
        inside("In", "Body")
        inside("Deep", "In")
        add("Body", "Base", (0, 0), (0.8, 0))
        add("Body", "Pole", (0.8, 0), (1.4, 0.4), "Base")
        for (layer, name), ends in zip(HUNG, (((1.4, 0.4), (1.8, 0.5)), ((0.8, 0.2), (0.7, 0.6)), ((0.9, 0.1), (1.0, -0.4)),
                                              ((1.3, 0.5), (1.3, 0.9)))):
            add(layer, name, *ends)
            hang(layer, name, "Pole")
            add("Body", name + " own", *ends, "Pole")
        for layer, name in (("In", "Spread"), ("Body", "Spread own")):
            layers.active = named(layer)
            assert A.bone_relations_set(bone=name, keep_end_distance="0") == FIN
        for frame, turn in ((5, 0.4), (12, -0.3)):
            doc.frame_current = frame
            for layer, name in (("Body", "Base"), ("Body", "Pole"), *HUNG, *LIKE):
                b = bone(layer, name)
                named(layer).bone_set(name, angle=b["setup_angle"] + turn)
            part = 1.0 if frame == 5 else -0.5
            named("Body").bone_set("Pole", scale=tuple(1.0 + (s - 1.0) * part for s in scale))
        was = places()
        doc.frame_current = 0
        layers.active = named("Body")
        A.select_none()
        named("Body").select_bone("Pole")
        assert A.subdivide(number_cuts=str(cuts)) == FIN
        last = "Pole.%03d" % cuts
        assert {n: bone(l, n)["outer_parent"] for l, n in HUNG} == {
            "Tip": ("Body", last), "Low": ("Body", "Pole"), "Spread": ("Body", last), "Ring": ("Body", last)}
        assert {n: bone(l, n)["parent"] for l, n in LIKE} == {
            "Tip own": last, "Low own": "Pole", "Spread own": last, "Ring own": last}
        now = places()
        for frame in FRAMES:
            for _, n in HUNG:
                assert math.dist(was[frame][n], was[frame][n + " own"]) < 1e-4, (cuts, scale, frame, n)
                assert math.dist(now[frame][n], now[frame][n + " own"]) < 1e-4, (cuts, scale, frame, n, now[frame])
            if scale[0] == scale[1] or frame in (0, 5, 12):
                assert math.dist(was[frame]["Tip"], now[frame]["Tip"]) < 1e-4, (cuts, scale, frame)
print("ok")
