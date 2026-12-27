"""A brushed line's stamps follow its points' widths on the setup frame too: a point made 0 wide there draws the line
down to nothing, and between points the stamps take the width the line's outline has there (laid by
traced_line_dabs in src/gpu/raster_traced.cc, each stamp's size times its segment's widths). On a later frame they
are sized by the width shown, even where the setup frame's width was 0.

Run with:  OpenAnimate --background --python tests/test_point_width_stamps.py
"""

import oanim

ops = oanim.ops
_oanim = oanim._oanim

ops.wm.read_homefile(confirmed="1")
ops.layer.new()
doc = oanim.data.document
doc.frame_current = 0
layer = oanim.data.layers.active
xs = [-0.6, 0.0, 0.6]
layer.add_curve([(x, 0.0) for x in xs])
# Wide enough that its narrowest stamps are many pixels across (below one, a stamp stays a pixel and only fades).
layer.set_shape_style(0, line_width=0.08)
pixel = 2.0 / doc.height


def dabs():
    """Each stamp drawn: (x, its own half size across, before the anti-aliased edge and the least size a stamp is
    drawn at: a stamp under a pixel is drawn a pixel's radius round, its paint cut to its share, make_stamp's
    SUB_PIXEL_RADIUS)."""
    return [(d[0], d[6] * pixel) for d in _oanim.traced_line_stamps(layer.id, 0, pixel)["dabs"]]


def near(stamps, x, reach=0.01):
    found = [r for sx, r in stamps if abs(sx - x) < reach]
    assert found, ("no stamp near", x)
    return sum(found) / len(found)


full = near(dabs(), xs[0])
assert full > 15 * pixel, ("the line drawn at its width", full / pixel)

# The last point made 0 wide on the setup frame, as Point Width does it.
layer.select_points(range(3), False)
layer.select_points([2])
assert ops.mesh.radius_scale(factor="0") == {"FINISHED"}
assert abs(layer.radii[2]) < 1e-6, layer.radii
stamps = dabs()
assert near(stamps, xs[0]) > 0.95 * full, "the start keeps its width"
end = near(stamps, xs[2] - 0.005, 0.005)
assert end < 0.05 * full, ("the line drawn down to nothing where its point is 0 wide", end / full)
# And the paint laid there (drawn a pixel round, its share of it).
ends = [d for d in _oanim.traced_line_stamps(layer.id, 0, pixel)["dabs"] if abs(d[0] - (xs[2] - 0.005)) < 0.005]
paint = [d[5] for d in sorted(ends)]
assert all(b <= a + 1e-6 for a, b in zip(paint, paint[1:])) and paint[-1] < 0.05, ("the paint laid there going to nothing too", paint)
# Between the points, the width the outline has there.
widths = layer.shape_widths(0, 64)
for x in (0.15, 0.3, 0.45):
    w = min(widths, key=lambda p: abs(p[0] - x))
    got = near(stamps, w[0], 0.004) / full
    assert abs(got - w[2]) < 0.06, ("a stamp sized as the outline's width there", x, got, w[2])

# On a later frame the 0 wide end widened again: its stamps grow with it.
doc.auto_key = True
doc.frame_current = 10
layer.select_points([2])
layer.mean_radius = 1.0
assert abs(layer.radii[2] - 1.0) < 1e-6, layer.radii
stamps = dabs()
end = near(stamps, xs[2] - 0.005, 0.005)
assert end > 0.9 * full, ("a point widened after the setup frame draws its width", end / full)
doc.frame_current = 0
assert near(dabs(), xs[2] - 0.005, 0.005) < 0.05 * full, "the setup frame still 0 wide there"

print("point width stamps: ok")
