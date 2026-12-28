"""A drawing given a place, turn or size of its own inside a live copy of a group shows where its original's place in the group puts it.
Once the group's copy is broken, its original deleted, or the copy pasted alone, it stays where it showed: the group carried
whole by a bone, on no bone, in the bone layer's own group, moved by keys, and with the drawing keyed.

Run with:  OpenAnimate --background --python tests/test_copied_group_own_place.py
"""
import math

import oanim

ops, layers, doc, wm = oanim.ops, oanim.data.layers, oanim.data.document, oanim.wm
FIN = {"FINISHED"}
FRAMES = (0, 5, 10, 14, 20)


def by_id(which):
    return next(layer for layer in layers.all() if layer.id == which)


def only(which):
    for layer in layers.all():
        layer.selected = layer.id == which
    layers.active = by_id(which)


def drawing(name, x, into=0):
    ops.layer.select_none()
    assert ops.layer.new() == FIN
    layer = layers.active
    layer.name = name
    layer.add_curve([(x, 0), (x + .3, 0), (x + .25, .4), (x, .3)], closed=True, fill=True)
    if into and (layer.parent is None or layer.parent.id != into):
        only(layer.id)
        assert ops.layer.move_to_group(group=str(into)) == FIN
    return layer.id


def film(which):
    shown = []
    for frame in FRAMES:
        doc.frame_current = frame
        shown.append([tuple(p[:2]) for p in by_id(which).shown()[0]])
    doc.frame_current = 0
    return shown


def furthest(a, b):
    return max(math.dist(p, q) for one, other in zip(a, b, strict=True) for p, q in zip(one, other, strict=True))


for carried in ("", "LAYER", "POINTS"):
    for keyed in (False, True):
        for how in ("break", "delete", "paste"):
            what = (carried or "no bone", "keyed" if keyed else "still", how)
            assert ops.wm.read_homefile(confirmed="1") == FIN
            doc.frame_current, doc.auto_key, doc.frame_end = 0, True, 24
            assert ops.layer.new_bone() == FIN
            rig = layers.active.id
            assert ops.armature.bone_add(name="low", head_x="0", head_y="0", tail_x="0", tail_y=".6", parent="") == FIN
            one, two = drawing("one", 0, rig), drawing("two", .5, rig)
            for which in (one, two):
                by_id(which).selected = True
            layers.active = by_id(two)
            assert ops.layer.group() == FIN
            group = layers.active.id
            if carried:
                only(group)
                assert ops.layer.parent_bone_set(bone="low", deform=carried) == FIN
            doc.frame_current = 10
            by_id(rig).bone_set("low", angle=1.9)
            by_id(group).location_x = .2
            if keyed:
                doc.frame_current = 20
                by_id(two).location_y, by_id(two).rotation = .3, 30
            doc.frame_current = 0
            only(group)
            assert ops.layer.make_reference() == FIN
            copy = layers.active.id
            by_id(copy).location_x = .4
            own = next(child.id for child in by_id(copy).children if child.name.startswith("two"))
            other = next(child.id for child in by_id(copy).children if child.id != own)
            by_id(own).location_x, by_id(own).location_y, by_id(own).rotation, by_id(own).scale_x = .7, -.4, 25, 1.4
            doc.frame_current = 1
            doc.frame_current = 0
            was = film(own), film(other)
            assert not carried or furthest(was[0][:1] * len(FRAMES), was[0]) > .05, what
            serial = wm.banner_report()[0]
            only(group if how == "delete" else copy)
            if how == "paste":
                assert ops.layer.copy() == FIN
                there = {layer.id for layer in layers.all()}
                only(copy)
                assert ops.layer.paste() == FIN
                new = [layer for layer in layers.all() if layer.id not in there and layer.point_count]
                own = next(layer.id for layer in new if layer.name.startswith("two"))
                other = next(layer.id for layer in new if layer.id != own)
            else:
                assert (ops.layer.delete if how == "delete" else ops.layer.break_reference)() == FIN
            said = wm.banner_report()
            now = film(own), film(other)
            assert max(furthest(a, b) for a, b in zip(was, now)) < 2e-3, (what, [furthest(a, b) for a, b in zip(was, now)], said)
            assert said[0] == serial or "check the other frames" not in said[3], (what, said)
print("test_copied_group_own_place: ok")
