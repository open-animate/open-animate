"""A click picks a layer only where it shows: not where a sub shape cut it away.

Run with:  OpenAnimate --background --python tests/test_pick_cut_away.py
"""

import oanim

doc, L, ops = oanim.data.document, oanim.data.layers, oanim.ops
OK, NO = {"FINISHED"}, {"CANCELLED"}


def boxes(op, other):
    """A box 0..1 with another as its sub shape, and an empty layer over it."""
    ops.wm.read_homefile(confirmed="1")
    layer = L.active
    layer.add_primitive("BOX", [(0, 0), (1, 1)], fill=True)
    first = layer.shape_ids[0]
    layer.add_primitive("BOX", other, fill=True)
    sub = next(i for i in layer.shape_ids if i != first)
    assert ops.mesh.shape_parent_set(shape=str(sub), parent=str(first)) == OK
    assert ops.mesh.shape_op_set(shape=str(sub), op=op) == OK
    ops.layer.new()
    return layer, L.active


def picked(layer, top, x, y=0.5):
    ops.layer.select_none()
    L.active = top
    ops.layer.select_at(x=str(x), y=str(y))
    return L.active.id == layer.id


# --- Where it was cut away, and over the shape that cut it
layer, top = boxes("SUBTRACT", [(0.5, -0.5), (2, 1.5)])
got = [picked(layer, top, x) for x in (0.25, 0.75, 1.5)]
assert got == [True, False, False], got

# --- An Intersect that leaves nothing shows nowhere
layer, top = boxes("INTERSECT", [(3, 0), (4, 1)])
got = [picked(layer, top, x) for x in (0.5, 3.5)]
assert got == [False, False], got

# --- One that leaves a part shows there
layer, top = boxes("INTERSECT", [(0.5, 0), (4, 1)])
got = [picked(layer, top, x) for x in (0.25, 0.75, 3.5)]
assert got == [False, True, False], got

# --- A fill worked into another layer's by a Boolean is that layer's: only its own line, which stays, is clicked
ops.wm.read_homefile(confirmed="1")
base = L.active
base.add_primitive("BOX", [(0, 0), (1, 1)], fill=True)
base.set_shape_style(0, has_outline=False)
ops.layer.new()
cutter = L.active
cutter.name = "cutter"
cutter.add_primitive("BOX", [(0.5, -0.5), (2, 1.5)], fill=True)
cutter.set_shape_style(0, has_outline=True)
L.active = base
assert ops.object.modifier_add(type="BOOLEAN", targets="cutter") == OK
index = next(i for i, m in enumerate(base.modifiers) if m["type"] == "BOOLEAN")
assert ops.object.modifier_boolean_set(index=str(index), operation="SUBTRACT") == OK
assert cutter.evaluated()[2][0][3] == "FILL", cutter.evaluated()[2]
ops.layer.new()
top = L.active
got = [(picked(base, top, x), picked(cutter, top, x)) for x in (0.25, 1.25, 2.0)]
assert got == [(True, False), (False, False), (False, True)], got

print("ok")
