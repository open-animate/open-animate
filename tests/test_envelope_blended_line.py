"""Envelope's Blended on an open line, through the fitting hook (_oanim.envelope_map_test; the panel offers Blended
only on a loop), and the hook's Standard against Curve Deform's own Envelope. What Blended promises on a line:

- At rest nothing moves; the line moved as a whole moves the drawing exactly.
- A point on the line goes exactly where the line takes it (Pre-Blend 0), whatever the Post-Blend.
- It carries the drawing but never turns it: the line turned about its middle leaves a point on the middle's normal
  where it was (the places either side move equally and oppositely).
- It is smooth across the line and near it: no jumps, and its stretch changes smoothly.
- Post-Blend: above 0 a point near a bent end follows it more, below 0 less; below 0 the places past its reach have no
  say, so a point far off follows only the part of the line near it.
- Pre-Blend: a point on the line no longer exactly on it.
- Its shortcuts (pieces far off read in groups) still give the plain blend over every place along the line.

Run with:  OpenAnimate --background --python tests/test_envelope_blended_line.py
"""

import math

import _oanim
import oanim

ops = oanim.ops
layers = oanim.data.layers
doc = oanim.data.document


def third(a, b):
    return (a[0] + (b[0] - a[0]) / 3, a[1] + (b[1] - a[1]) / 3)


def straight(points):
    """Segments straight between the points, each handle a third of the way to its neighbour."""
    return [[points[i], third(points[i], points[i + 1]), third(points[i + 1], points[i]), points[i + 1]]
            for i in range(len(points) - 1)]


def bezier(c, t):
    u = 1.0 - t
    return tuple(c[0][k] * u ** 3 + 3 * c[1][k] * u * u * t + 3 * c[2][k] * u * t * t + c[3][k] * t ** 3 for k in range(2))


def blended(rest, now, points, **settings):
    got = _oanim.envelope_map_test(rest, now, points, closed=False, method="BLENDED", **settings)
    assert all(math.isfinite(v) for p in got for v in p), settings
    return got


def worst(a, b):
    return max(math.dist(p, q) for p, q in zip(a, b))


LINE = [(-0.6, 0.0), (0.0, 0.0), (0.6, 0.0)]
rest = straight(LINE)
drawing = [(x * 0.1, y * 0.1) for x in range(-8, 9) for y in range(-3, 4) if y != 0]
on_line = [bezier(rest[s], k / 8) for s in range(2) for k in range(8)] + [LINE[-1]]

# At rest nothing moves; moved as a whole, the drawing moves exactly.
for settings in ({}, {"post_blend": -2.0}, {"post_blend": 1.0}, {"pre_blend": 1.0}):
    assert worst(blended(rest, rest, drawing, **settings), drawing) < 1e-6, ("rest", settings)
    shift = [[(p[0] + 0.15, p[1] - 0.05) for p in c] for c in rest]
    want = [(p[0] + 0.15, p[1] - 0.05) for p in drawing]
    assert worst(blended(rest, shift, drawing, **settings), want) < 1e-5, ("moved as a whole", settings)

# The right half bent up by its end and handles: a point on the line goes where the line takes it.
bent = [rest[0], [LINE[1], (0.2, 0.05), (0.45, 0.2), (0.55, 0.3)]]
for post in (-10.0, -2.0, 0.0, 1.0, 10.0):
    got = blended(rest, bent, on_line, post_blend=post)
    want = [bezier(bent[0], k / 8) for k in range(8)] + [bezier(bent[1], k / 8) for k in range(8)] + [bent[1][3]]
    assert worst(got, want) < 1e-5, ("on the line, exactly", post, worst(got, want))

# Turned about its middle: Blended carries but never turns, so a point on the middle's normal stays.
turn = math.radians(30)
turned = [[(math.cos(turn) * p[0] - math.sin(turn) * p[1], math.sin(turn) * p[0] + math.cos(turn) * p[1]) for p in c]
          for c in rest]
up = [(0.0, 0.2), (0.0, -0.35)]
got = blended(rest, turned, up)
assert worst(got, up) < 1e-4, ("never turned", got)
rigid = [(math.cos(turn) * p[0] - math.sin(turn) * p[1], math.sin(turn) * p[0] + math.cos(turn) * p[1]) for p in up]
assert worst(got, rigid) > 0.05, "a turn would have moved them"

# Smooth across the line and along it, near the bent half.
across = [(0.3, -0.3 + k / 1000) for k in range(601)]
got = blended(rest, bent, across)
steps = [math.dist(a, b) for a, b in zip(got, got[1:])]
changes = [b - a for a, b in zip(steps, steps[1:])]
step = 1 / 1000
assert max(steps) < 3 * step, ("no seam", max(steps) / step)
assert max(abs(a - b) for a, b in zip(changes, changes[1:])) < 0.03 * step, "no crease"

# Post-Blend: a point near the bent end follows it more above 0, less below.
near_end = [(0.45, 0.1)]
follows = {}
for post in (-2.0, 0.0, 1.0):
    q = blended(rest, bent, near_end, post_blend=post)[0]
    follows[post] = q[1] - near_end[0][1]
assert follows[-2.0] < follows[0.0] - 0.005 < follows[1.0] - 0.01, follows

# Below 0, places past the reach have no say: a point far off the left end follows only the left half, which stays.
lifted = [rest[0], [LINE[1], rest[1][1], rest[1][2], (0.6, 0.2)]]
far = [(-3.0, 0.0)]
assert math.dist(blended(rest, lifted, far, post_blend=-10.0)[0], far[0]) < 1e-6, "past the reach"
assert math.dist(blended(rest, lifted, far, post_blend=0.0)[0], far[0]) > 1e-3, "at 0 everything has a say"

# Pre-Blend: a point on the line shares with the places near it, so no longer exactly on it.
got = blended(rest, bent, on_line, pre_blend=1.0)
want = [bezier(bent[0], k / 8) for k in range(8)] + [bezier(bent[1], k / 8) for k in range(8)] + [bent[1][3]]
assert worst(got, want) > 1e-3, "Pre-Blend evens it out"

# Read in groups far off, it is still the plain blend over every place: each piece between two places (256 to a
# segment) read at its two Gauss points, the move running evenly along it, weighed by its length times the distance's
# weight (in shares of the line's size at rest: d^-q times (1 + (0.02 / d)^2)^((3 - q) / 2), q = 2.31 times 2^(0.93
# Post-Blend); below 0 ((R - d) / (R d))^q within the reach R = 1 + 1.75 / -Post-Blend, at least 1.25 times the
# nearest place's distance). Points off the line further than a few pieces, so no piece is read closely.
PLACES = 256
places_rest = [bezier(c, k / PLACES) for c in rest for k in range(PLACES)] + [rest[-1][3]]
curly = [[LINE[0], (-0.4, 0.15), (-0.2, 0.3), (0.0, 0.2)], [(0.0, 0.2), (0.2, 0.1), (0.4, -0.15), (0.6, -0.1)]]
# Curly's points and handles stay as far along as at rest, so its places move only up and down; swept's move along
# the line too, by different amounts along it (a group read whole keeps how its move changes across it, its first
# moments, in x as well as y).
swept = [[(-0.5, 0.1), (-0.45, 0.25), (-0.1, 0.3), (0.05, 0.15)],
         [(0.05, 0.15), (0.3, 0.0), (0.35, -0.2), (0.7, -0.05)]]
lo = (min(p[0] for p in places_rest), min(p[1] for p in places_rest))
hi = (max(p[0] for p in places_rest), max(p[1] for p in places_rest))
size = math.dist(lo, hi)
G = 0.28867513459481288


def plain_blend(point, post, now):
    places_now = [bezier(c, k / PLACES) for c in now for k in range(PLACES)] + [now[-1][3]]
    q = 2.31 * 2 ** (0.93 * post)
    pieces = []
    for j in range(len(places_rest) - 1):
        a, b = places_rest[j], places_rest[j + 1]
        ma = (places_now[j][0] - a[0], places_now[j][1] - a[1])
        mb = (places_now[j + 1][0] - b[0], places_now[j + 1][1] - b[1])
        length = math.dist(a, b) / size
        for t in (0.5 - G, 0.5 + G):
            at = (a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t)
            pieces.append((math.dist(point, at) / size, 0.5 * length,
                           (ma[0] + (mb[0] - ma[0]) * t, ma[1] + (mb[1] - ma[1]) * t)))
    reach = 0.0
    if post < 0.0:
        nearest = min(d for d, _, _ in pieces)
        reach = max(1.0 + 1.75 / -post, 1.25 * nearest)
    total, sx, sy = 0.0, 0.0, 0.0
    for d, length, move in pieces:
        if reach > 0.0:
            if d >= reach:
                continue
            weight = ((reach - d) / (reach * d)) ** q
        else:
            weight = d ** -q
        if q < 3.0:
            weight *= (1.0 + (0.02 / d) ** 2) ** ((3.0 - q) / 2)
        total += length * weight
        sx += length * weight * move[0]
        sy += length * weight * move[1]
    return (point[0] + sx / total, point[1] + sy / total)


off_line = [(-0.5, 0.06), (-0.1, -0.08), (0.05, 0.3), (0.3, 0.12), (0.55, -0.25), (0.75, 0.05), (-0.9, -0.3),
            (0.0, 0.7), (0.2, -0.6), (1.4, 0.9)]
# Post-Blend 3 is a power of about 16: the expansion misses more of a group the higher the power, so it is read
# whole only further off (read whole from as near as at Post-Blend 0, a point beyond the line's end misses by 0.6% of
# its size).
for now, post in ((curly, -2.0), (curly, 0.0), (curly, 1.0), (curly, 3.0), (swept, -2.0), (swept, 0.0), (swept, 1.0)):
    got = blended(rest, now, off_line, post_blend=post)
    want = [plain_blend(point, post, now) for point in off_line]
    assert worst(got, want) < 5e-4 * size, ("the plain blend over every place", post, worst(got, want) / size)

# The hook's Standard is Curve Deform's Envelope.
doc.frame_current = 0
ops.layer.new()
line = layers.active
line.name = "Line"
line.add_curve(LINE, closed=False)
for i, p in enumerate(LINE):
    if i > 0:
        line.place_handle(0, i, "IN", third(p, LINE[i - 1]), keep_other=True)
    if i + 1 < len(LINE):
        line.place_handle(0, i, "OUT", third(p, LINE[i + 1]), keep_other=True)
ops.layer.new()
art = layers.active
art.name = "Art"
art.add_curve(drawing)
art.set_shape_style(0, line_width=0.0)
assert ops.object.modifier_add(type="CURVE_DEFORM") == {'FINISHED'}
art.modifier_set(0, layer=line.name, shape=line.shapes[0][0], precision=0.0, curve_method="ENVELOPE", even_spacing=False)
doc.frame_current = 6
line.set_point(2, bent[1][3])
line.place_handle(0, 1, "OUT", bent[1][1], keep_other=True)
line.place_handle(0, 2, "IN", bent[1][2], keep_other=True)
app = art.evaluated()[0]
hook = _oanim.envelope_map_test(rest, bent, drawing, closed=False, method="STANDARD")
assert worst(app, hook) < 1e-6, ("the hook is the app's Standard", worst(app, hook))
try:
    _oanim.envelope_map_test(rest, bent, drawing, method="SIDEWAYS")
    raise AssertionError("an unknown method")
except ValueError:
    pass

print("test_envelope_blended_line: OK")
