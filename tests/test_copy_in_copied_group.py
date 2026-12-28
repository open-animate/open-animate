"""A live copy put inside a live copy of a group shows where its original is, not at its own place: that is said as it is put there, its place
can't be dragged, and it stays where it shows once the group's copy is broken. What goes by its own place in there still can be.

Run with:  OpenAnimate --background --python tests/test_copy_in_copied_group.py
"""
import math

import oanim

ops, layers, doc, wm = oanim.ops, oanim.data.layers, oanim.data.document, oanim.wm
FIN = {"FINISHED"}


def by_id(which):
    return next(layer for layer in layers.all() if layer.id == which)


def only(which):
    for layer in layers.all():
        layer.selected = layer.id == which
    layers.active = by_id(which)


def drawing(name, x):
    ops.layer.select_none()
    assert ops.layer.new() == FIN
    layers.active.name = name
    layers.active.add_curve([(x, 0), (x + .3, 0), (x + .25, .4)], closed=True, fill=True)
    return layers.active.id


def shows(which):
    # (Worked out anew.)
    doc.frame_current = 1
    doc.frame_current = 0
    return [tuple(p[:2]) for p in by_id(which).shown()[0]]


def same(a, b):
    return all(math.dist(p, q) < 2e-3 for p, q in zip(a, b, strict=True))


def copy_of(which):
    only(which)
    assert ops.layer.make_reference() == FIN
    return layers.active.id


doc.frame_current, doc.auto_key = 0, True
one, other = drawing("one", 0), drawing("other", -.8)
only(one)
assert ops.layer.group() == FIN
group = layers.active.id
by_id(group).location_y = .3
copy = copy_of(group)
by_id(copy).location_x = .5
put_in, beside = copy_of(other), copy_of(other)
assert ops.wm.tool_transform_layer() == FIN

# --- By itself it is where it is put; in the copied group its own place shows nothing, which is said, and there is nothing to drag ------
by_id(put_in).location_x = .2
only(put_in)
assert wm.layer_box()["layers"] == [put_in]
serial = wm.banner_report()[0]
assert ops.layer.move_to_group(group=str(copy)) == FIN
said = wm.banner_report()
assert said[0] != serial and '"other" is in a live copy now' in said[3], said
was = shows(put_in)
by_id(put_in).location_x = -.6
assert same(was, shows(put_in))
assert not wm.layer_box()["layers"]
only(copy)
assert wm.layer_box()["layers"] == [copy], "the copy itself is moved as ever"

# --- With bones of its own, or a drawing of its own there: placed by themselves -------------------------------------------------------
own = drawing("own", .4)
told = wm.banner_report()[0]
assert ops.layer.move_to_group(group=str(copy)) == FIN and wm.banner_report()[0] == told
assert wm.layer_box()["layers"] == [own]
only(beside)
assert ops.layer.move_to_group(group=str(group)) == FIN and wm.banner_report()[0] == told
assert wm.layer_box()["layers"] == [beside], "in a group that is no copy"

# --- The copy of the group broken: it stays where it showed, and can be moved ------------------------------------------------------------
was = shows(put_in)
only(copy)
assert ops.layer.break_reference() == FIN
assert same(was, shows(put_in)), (was, shows(put_in))
only(put_in)
assert wm.layer_box()["layers"] == [put_in]
by_id(put_in).location_x += .3
assert not same(was, shows(put_in))
print("test_copy_in_copied_group: ok")
