"""A line's width between its points (data/vector: curve_segment_widths) runs smoothly, a monotone cubic by distance
along each segment: a taper eased through several points shows no corner at them, a width running straight through
them stays straight, it never goes past either end's width (level where it turns back), and a point put in on the line
takes the width shown there.

Run with:  OpenAnimate --background --python tests/test_line_widths_smooth.py
"""

import oanim

ops = oanim.ops


def line(radii, step=0.1, at=None):
    """A straight open line along x, a point every `step` (or at the places `at`), with these radii."""
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new()
    layer = oanim.data.layers.active
    layer.add_curve([(x, 0.0) for x in (at or [i * step for i in range(len(radii))])])
    for i, r in enumerate(radii):
        layer.select_points(range(len(radii)), False)
        layer.select_points([i])
        layer.mean_radius = r
    assert all(abs(a - b) < 1e-5 for a, b in zip(layer.radii, radii)), layer.radii
    return layer


def width_at(widths, x):
    for a, b in zip(widths, widths[1:]):
        if a[0] <= x <= b[0]:
            u = (x - a[0]) / max(b[0] - a[0], 1e-12)
            return a[2] + (b[2] - a[2]) * u
    raise ValueError(x)


H = 0.004

# --- A taper eased through its points: no corner at them -----------------------------------------------------------
layer = line([0.0, 0.5, 0.8, 0.95, 1.0])
w = layer.shape_widths(0, 128)
for i, r in enumerate([0.0, 0.5, 0.8, 0.95, 1.0]):
    assert abs(width_at(w, i * 0.1) - r) < 1e-4, (i, width_at(w, i * 0.1))
for x in (0.1, 0.2, 0.3):
    left = (width_at(w, x) - width_at(w, x - H)) / H
    right = (width_at(w, x + H) - width_at(w, x)) / H
    assert abs(left - right) < 0.15 * max(left, right), ("a corner at", x, left, right)
assert all(b[2] >= a[2] - 1e-6 for a, b in zip(w, w[1:])), "it only widens, never past a point's width"

# --- A width running straight through its points stays straight ------------------------------------------------------
w = line([0.0, 0.25, 0.5, 0.75, 1.0]).shape_widths(0, 128)
for x in (0.05, 0.15, 0.25, 0.35):
    assert abs(width_at(w, x) - x * 2.5) < 2e-3, (x, width_at(w, x))

# A long gentle rise then a short steep one: the slope at the point between leans to the gentle side, so the long
# stretch rises steadily through its middle (a slope leaning to the steep side would sag it flat, held at its first
# width, then jump) and never past either end.
w = line([1.0, 1.05, 3.0, 3.0], at=[0.0, 0.4, 0.45, 0.85]).shape_widths(0, 128)
gentle = [p[2] for p in w if p[0] <= 0.4]
assert min(gentle) > 1.0 - 1e-4 and max(gentle) < 1.05 + 1e-4, (min(gentle), max(gentle))
assert 1.01 < width_at(w, 0.2) < 1.035, width_at(w, 0.2)

# --- Where it turns back, level, and never past the narrowest point --------------------------------------------------
w = line([1.0, 0.4, 1.0]).shape_widths(0, 128)
assert min(p[2] for p in w) > 0.4 - 1e-5
assert width_at(w, 0.1 + H) - 0.4 < 0.01 and width_at(w, 0.1 - H) - 0.4 < 0.01, "level at the narrowest"

# --- A point put in on the line takes the width shown there ---------------------------------------------------------
layer = line([0.0, 0.5, 0.8, 0.95, 1.0])
before = layer.shape_widths(0, 128)
point = layer.split_segment(0, 1, 0.5)
x = layer.points[point][0]
assert abs(layer.radii[point] - width_at(before, x)) < 2e-3, (layer.radii[point], width_at(before, x))
assert layer.radii[point] > 0.65 + 0.01, "more than halfway between its neighbours: the eased width, not a straight one"

print("line widths smooth: ok")
