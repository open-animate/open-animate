"""Mirror X with the point tools that once left the other side as it was: Slide in a drawing that mirrors itself (its
points, and the handles refitted beside them), Smooth Points in a frame-by-frame one, and Peak and Smooth between a _L and
_R pair.

Run with:  OpenAnimate --background --python tests/test_mirror_point_tools.py
"""

import math

import oanim

ops = oanim.ops
FIN = {"FINISHED"}
SHAPE = [(0.3, 0.0), (0.6, 0.1), (0.7, 0.4), (0.5, 0.6), (0.2, 0.35)]


def fresh(pair, fbf=False):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    layers = oanim.data.layers
    layers.active.name = "Ear_L"
    layers.active.add_curve(SHAPE, closed=True, fill=True)
    if pair:
        ops.layer.select_none()
        ops.layer.new()
        layers.active.name = "Ear_R"
    layers.active.add_curve([(-x, y) for x, y in SHAPE], closed=True, fill=True)
    for layer in layers.all():
        if fbf:
            assert ops.layer.convert_to_fbf(layer=str(layer.id)) == FIN
        ops.layer.mirror_x_set(on="1", layer=str(layer.id))
    layers.active = layers["Ear_L"]
    ops.mesh.select_none()
    return layers["Ear_L"], layers["Ear_R"] if pair else layers["Ear_L"]


def outline(layer, shape, sign=1):
    return [(sign * p[0], p[1]) for p in layer.evaluated_outline(shape, steps=8)[0]]


def apart(a, b):
    return max(max(min(math.dist(p, q) for q in v) for p in u) for u, v in ((a, b), (b, a)))


for pair in (False, True):
    for fbf in (False, True):
        for picked in ([2], [1, 2]):
            for name, tool in (("slide", lambda: ops.mesh.slide(factor="0.4")),
                               ("slide back", lambda: ops.mesh.slide(factor="-0.4")),
                               ("smooth points", lambda: ops.mesh.smooth_points(factor="0.5", repeat="2")),
                               ("peak", ops.mesh.peak), ("smooth", ops.mesh.smooth)):
                left, right = fresh(pair, fbf)
                left.select_points(picked)
                was = outline(left, 0)
                if name == "smooth":
                    assert ops.mesh.peak() == FIN
                    was = outline(left, 0)
                assert tool() == FIN, name
                a, b = outline(left, 0), outline(right, 0 if pair else 1, -1)
                assert apart(a, was) > 1e-3, (name, "did nothing")
                assert apart(a, b) < 1e-4, (name, pair, fbf, picked, apart(a, b))

# One closed shape across the axis: the handle of the point on the axis, refitted on one side, is refitted on the other.
assert ops.wm.read_homefile(confirmed="1") == FIN
layer = oanim.data.layers.active
layer.add_curve([(0, -0.5), (0.5, -0.2), (0.4, 0.4), (0, 0.6), (-0.4, 0.4), (-0.5, -0.2)], closed=True, fill=True)
ops.layer.mirror_x_set(on="1", layer=str(layer.id))
ops.mesh.select_none()
layer.select_points([2])
was = outline(layer, 0)
assert ops.mesh.slide(factor="0.5") == FIN
now = outline(layer, 0)
assert apart(now, outline(layer, 0, -1)) < 1e-3, apart(now, outline(layer, 0, -1))
assert layer.points[2][:2] != (0.4, 0.4) and abs(layer.points[2][0] + layer.points[4][0]) < 1e-5
print("mirror point tools: ok")
