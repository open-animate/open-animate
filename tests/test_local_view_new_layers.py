"""Local View (/) shows what is made while it is on: a new layer, a copy, a paste (and a layer converted, which needs a window); not the layers it left out,
even when a new group goes round one of them.

Run with:  OpenAnimate --background --python tests/test_local_view_new_layers.py
"""

import oanim

ops, layers, wm = oanim.ops, oanim.data.layers, oanim.wm
FIN = {"FINISHED"}


def pick(*names):
    for l in layers.all():
        l.select = l.name in names
    layers.active = next(l for l in layers.all() if l.name == names[0])


def start():
    """Two drawings, the second alone in Local View."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    layers.active.name = "Out"
    layers.active.add_primitive("BOX", [(-0.5, -0.5), (0.5, 0.5)], fill=True)
    ops.layer.new()
    layers.active.name = "In"
    layers.active.add_primitive("BOX", [(-0.2, -0.2), (0.2, 0.2)], fill=True)
    if wm.local_view():
        ops.view.local_view()
    pick("In")
    assert ops.view.local_view() == FIN and len(wm.local_view()) == 1
    return {l.name for l in layers.all()}


for name, make in (("a new layer", ops.layer.new), ("a new raster layer", ops.layer.new_raster),
                   ("a copy", ops.layer.duplicate), ("a paste", lambda: ops.layer.copy() and ops.layer.paste())):
    before = start()
    assert make() == FIN, name
    made = {l.name for l in layers.all()} - before
    assert made and made <= set(wm.local_view()), (name, "isn't in Local View", made, wm.local_view())
    assert "Out" not in wm.local_view(), name

# A group made round one that shows and one that doesn't: that one still doesn't.
start()
pick("In", "Out")
assert ops.layer.group() == FIN
assert wm.local_view() == ["In"], wm.local_view()

# With Local View off nothing goes in.
start()
assert ops.view.local_view() == FIN and wm.local_view() == []
assert ops.layer.new() == FIN and wm.local_view() == []
print("Local View takes new layers: OK")
