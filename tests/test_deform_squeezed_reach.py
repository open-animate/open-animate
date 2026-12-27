"""A point dragged under a cage bent hard goes on to where it is put while it still gets nearer, however much the cage squeezes
on the way: every place aimed at here is one a point of the drawing shows at, so there is somewhere to land.

Run with:  OpenAnimate --background --python tests/test_deform_squeezed_reach.py
"""

import math

import oanim

doc = oanim.data.document
layers = oanim.data.layers
ops = oanim.ops
doc.auto_key = True
anchor = layers.active
PLACES = [(x * 0.4 - 0.6, y * 0.4 - 0.6) for x in range(4) for y in range(4)]


def new_layer(name):
    layers.active = anchor
    ops.layer.new()
    layers.active.name = name
    return layers.active


def farthest(name, corner):
    """The most any point stays off a place another of the drawing shows at, under a box with its one corner moved."""
    doc.frame_current = 0
    cage = new_layer(name)
    assert cage.add_primitive("BOX", [(-1, -1), (1, 1)])
    art = new_layer(name + " art")
    art.add_curve(PLACES)
    assert ops.object.modifier_add(type="CAGE_DEFORM") == {'FINISHED'}
    at = len(art.modifiers) - 1
    art.modifier_set(at, cage_method="MEAN_VALUE", resample_self=True)
    art.modifier_set(at, layer=cage.name, shape=cage.shapes[0][0])
    stored = [p[:2] for p in art.points]
    doc.frame_current = 10
    for i, p in enumerate(cage.points):
        if p[0] > 0 and p[1] > 0:
            cage.set_point(i, corner)
    doc.frame_current = 11
    doc.frame_current = 10
    shown = [p[:2] for p in art.shown()[0]]
    most = 0.0
    for i in range(len(PLACES)):
        for k in range(len(PLACES)):
            if k != i:
                art.place_point(i, shown[k])
                most = max(most, math.dist(art.shown()[0][i][:2], shown[k]))
                art.set_point(i, stored[i])
    print("farthest", name, round(most, 5), flush=True)
    return most


assert farthest("Pushed in", (0.02, 0.02)) < 0.01, "it stopped 0.075 short"
assert farthest("Pulled out", (5.0, 5.0)) < 0.2, "it stopped 0.76 short"
print("deform_squeezed_reach OK")
