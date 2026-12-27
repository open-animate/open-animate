"""The Thickness brush on a line with few points: the line gets as thick under the brush as it asks, though its width
is kept only at its points; with Dyntopo it adds points there, so only the part under the brush changes.

Run with:  OpenAnimate --background --python tests/test_thickness_few_points.py
"""

import math

import oanim
from oanim import _oanim

ops = oanim.ops
# One dab at full strength adds this to the width in the brush's middle.
STEP = 0.25


def line(*points):
    """A new file with one open line through `points`."""
    ops.wm.read_homefile(confirmed="1")
    layer = oanim.data.layers.active
    layer.key_whole_drawing = False
    layer.add_curve([(float(x), float(y)) for x, y in points])
    # A selection is an undo step in the app; here the line must be one to undo back to.
    ops.mesh.select_all()
    ops.mesh.select_none()
    return layer


def widths(layer):
    """Each point's width: its radius times its own size."""
    return [r * _oanim.layer_point_pen_data(layer.id, i)["size_scale"] for i, r in enumerate(layer.radii)]


def along(layer):
    """(x, width) of each point, left to right."""
    return sorted((p[0], w) for p, w in zip(layer.points, widths(layer)))


def width_at(layer, x):
    """The width at x on a straight line along x, even between its points."""
    pts = along(layer)
    for (x0, w0), (x1, w1) in zip(pts, pts[1:]):
        if x0 <= x <= x1:
            return w0 + (w1 - w0) * ((x - x0) / (x1 - x0) if x1 > x0 else 0.0)
    raise AssertionError(("off the line", x))


def thicken(*xs, **options):
    settings = {"radius": 0.4, "strength": 1.0} | options
    return ops.sculpt.stroke(brush="THICKNESS", path=";".join("%r,0.0" % float(x) for x in xs), **settings)


# The middle of a long stretch: as thick there as asked, though the brush reaches neither point.
layer = line((0, 0), (4, 0))
assert thicken(2) == {'FINISHED'}
assert abs(width_at(layer, 2.0) - (1.0 + STEP)) < 1e-3, along(layer)
a, b = widths(layer)
assert abs(a - b) < 1e-4, ("the same both ways from the middle", a, b)
assert len(layer.points) == 2, "no points added"

# Dab after dab, as a held brush.
layer = line((0, 0), (4, 0))
assert thicken(*[2] * 6) == {'FINISHED'}
assert abs(width_at(layer, 2.0) - (1.0 + 6 * STEP)) < 1e-3, along(layer)

# Nearer one end: still as asked under the brush, that end the thicker, neither far past it.
layer = line((0, 0), (4, 0))
assert thicken(1) == {'FINISHED'}
a, b = widths(layer)
assert abs(width_at(layer, 1.0) - (1.0 + STEP)) < 4e-3, along(layer)
assert 1.0 < b < a <= 1.0 + 1.22 * STEP, (a, b)

# Thinner with invert, and never under nothing.
layer = line((0, 0), (4, 0))
assert thicken(2, 2, invert="1") == {'FINISHED'}
assert abs(width_at(layer, 2.0) - (1.0 - 2 * STEP)) < 1e-3, along(layer)
assert thicken(*[2] * 20, invert="1") == {'FINISHED'}
assert abs(width_at(layer, 2.0)) < 1e-3 and min(widths(layer)) >= 0.0, along(layer)

# On a point: that point takes all of it, and the others nothing.
for falloff in ("SMOOTH", "CONSTANT"):
    layer = line((0, 0), (1, 0), (2, 0), (3, 0), (4, 0))
    assert thicken(2, falloff=falloff) == {'FINISHED'}
    w = widths(layer)
    assert abs(w[2] - (1.0 + STEP)) < 1e-4, (falloff, w)
    assert [w[0], w[1], w[3], w[4]] == [1.0] * 4, (falloff, w)

# One stretch of several: its two points, not the next ones.
layer = line((0, 0), (2, 0), (6, 0), (8, 0))
assert thicken(4) == {'FINISHED'}
w = widths(layer)
assert w[0] == 1.0 and w[3] == 1.0 and abs(w[1] - (1.0 + STEP)) < 1e-3 and abs(w[2] - (1.0 + STEP)) < 1e-3, w

# Selected Only: a point not selected keeps its width.
layer = line((0, 0), (4, 0))
layer.select_points([0])
assert thicken(1.8, selected_only="1") == {'FINISHED'}
w = widths(layer)
assert w[0] > 1.05 and w[1] == 1.0, w

# A brush rubbed back and forth: the width grows evenly, with no jump from one dab to the next.
xs = [0.5 + 3.0 * (0.5 - 0.5 * math.cos(i * 0.35)) for i in range(40)]
last = None
for count in range(1, len(xs) + 1, 3):
    layer = line((0, 0), (4, 0))
    assert thicken(*xs[:count], radius=0.8) == {'FINISHED'}
    w = widths(layer)
    if last:
        assert all(abs(p - q) <= 3 * STEP * 1.5 for p, q in zip(w, last)), (count, last, w)
    last = w

# Posing on another frame: the same.
layer = line((0, 0), (4, 0))
oanim.data.document.frame_current = 10
assert thicken(2) == {'FINISHED'}
assert abs(width_at(layer, 2.0) - (1.0 + STEP)) < 1e-3, along(layer)

# Off the line: nothing.
layer = line((0, 0), (4, 0))
assert thicken(9) == {'CANCELLED'} and widths(layer) == [1.0, 1.0]

# --- Dyntopo: points go in under the brush, so only that part changes.
for frame in (0, 10):
    layer = line((0, 0), (4, 0))
    oanim.data.document.frame_current = frame
    assert thicken(2, 2, resolution=50.0) == {'FINISHED'}
    pts = along(layer)
    assert len(pts) > 6, (frame, pts)
    assert abs(width_at(layer, 2.0) - (1.0 + 2 * STEP)) < 0.02, (frame, pts)
    assert all(abs(w - 1.0) < 1e-5 for x, w in pts if abs(x - 2.0) > 0.4), ("only under the brush", frame, pts)
    assert all(abs(p[1]) < 1e-5 for p in layer.points), ("the line stays where it was", frame)
    oanim.data.document.frame_current = 10 - frame
    oanim.data.document.frame_current = frame
    assert along(layer) == pts, ("kept on leaving the frame and coming back", frame)

# One undo step takes the points out again.
layer = line((0, 0), (4, 0))
assert thicken(2, resolution=50.0) == {'FINISHED'}
assert len(layer.points) > 6
ops.ed.undo()
layer = oanim.data.layers.active
assert len(layer.points) == 2 and widths(layer) == [1.0, 1.0], along(layer)

# Only the stretch brushed takes points; the ones beside it keep theirs.
layer = line((0, 0), (2, 0), (6, 0), (8, 0))
assert thicken(4, resolution=50.0) == {'FINISHED'}
xs = [x for x, _ in along(layer)]
assert not [x for x in xs if 0.001 < x < 1.999 or 6.001 < x < 7.999], xs
assert len(xs) > 8, xs

# A line of uneven width keeps it outside the brush: the new points start at the width it showed there.
layer = line((0, 0), (4, 0))
assert thicken(4) == {'FINISHED'}
assert widths(layer) == [1.0, 1.0 + STEP], widths(layer)
before = along(layer)
assert thicken(1, resolution=50.0) == {'FINISHED'}
assert len(layer.points) > 6
for x, w in along(layer):
    if abs(x - 1.0) > 0.4:
        assert abs(w - (1.0 + STEP * x / 4.0)) < 1e-3, ("the width there as before", x, w)
assert abs(width_at(layer, 1.0) - (1.0 + STEP / 4.0 + STEP)) < 0.03, along(layer)

# The same where the width runs smoothly through several points, not straight from one to the next.
# (On the setup frame a new point's own size grows by its share of the width it starts with, so that has to be the one
# shown.)
def shown_at(x):
    return min(layer.shape_widths(0, 400), key=lambda p: abs(p[0] - x))[2]


for frame in (10, 0):
    layer = line((0, 0), (2, 0), (4, 0))
    layer.select_points([1])
    layer.mean_radius = 3.0
    oanim.data.document.frame_current = frame
    before = shown_at(0.5)
    assert abs(before - 1.5) > 0.02, ("a smooth run, off the straight one", frame, before)
    assert thicken(0.5, resolution=50.0) == {'FINISHED'}
    assert abs(width_at(layer, 0.5) - (before + STEP)) < 0.015, (frame, before, along(layer))

# Decimate takes out the points the line doesn't need, the thick part kept.
layer = line((0, 0), (4, 0))
assert thicken(2, 2, resolution=50.0) == {'FINISHED'}
every = len(layer.points)
layer = line((0, 0), (4, 0))
assert thicken(2, 2, resolution=50.0, decimate="1") == {'FINISHED'}
assert 3 <= len(layer.points) < every, (len(layer.points), every)
assert abs(width_at(layer, 2.0) - (1.0 + 2 * STEP)) < 0.08, along(layer)
assert abs(width_at(layer, 0.5) - 1.0) < 0.06, along(layer)

# Off the line: no points.
layer = line((0, 0), (4, 0))
assert thicken(9, resolution=50.0) == {'CANCELLED'} and len(layer.points) == 2

print("thickness few points ok")
