"""The handle fit (bezier_fit_handle_lengths): the two handle lengths of one cubic nearest a run of samples, its handles'
ways given. It reaches the best fit: a cubic's own samples give back its handles, and a deformed segment's edit wire
(each segment one Bezier) lies as near its true bend as one Bezier can. Settling the samples' places and refitting the
lengths in turn (Schneider's own steps) crept, and stopped after its rounds well short of that. A handle turned back
gives thirds of the chord; held steady, each stays between a thousandth of the chord and the chord.

Run with:  OpenAnimate --background --python tests/test_bezier_fit.py
"""

import math

import _oanim
import oanim

ops = oanim.ops
doc = oanim.data.document
layers = oanim.data.layers
wm = oanim.wm


def bez(c, t):
    s = 1.0 - t
    return tuple(s * s * s * c[0][i] + 3 * s * s * t * c[1][i] + 3 * s * t * t * c[2][i] + t * t * t * c[3][i]
                 for i in range(2))


def to_segment(p, a, b):
    ab = (b[0] - a[0], b[1] - a[1])
    l2 = ab[0] ** 2 + ab[1] ** 2
    t = 0.0 if l2 == 0 else max(0.0, min(1.0, ((p[0] - a[0]) * ab[0] + (p[1] - a[1]) * ab[1]) / l2))
    return math.hypot(p[0] - a[0] - ab[0] * t, p[1] - a[1] - ab[1] * t)


def rms_to(c, samples, steps=400):
    """How far the samples are from the cubic `c` (root mean square)."""
    line = [bez(c, k / steps) for k in range(steps + 1)]
    total = 0.0
    for q in samples:
        total += min(to_segment(q, line[k], line[k + 1]) for k in range(steps)) ** 2
    return math.sqrt(total / len(samples))


def unit(v):
    l = math.hypot(*v)
    return (v[0] / l, v[1] / l)


def cubic(p0, p3, t1, t2, a1, a2):
    return [p0, (p0[0] + t1[0] * a1, p0[1] + t1[1] * a1), (p3[0] + t2[0] * a2, p3[1] + t2[1] * a2), p3]


# --- A cubic's own samples give back its handles ----------------------------------------------------------------------
# Long and short handles, sampled unevenly (bunched toward its start), so the samples' places by distance are well off
# and the fit has to find them. Bunched hard, the first guess turns a handle back: not held steady, that gives thirds
# (below), so only a steady fit is asked to find its way from there.
P0, P3 = (0.0, 0.0), (1.0, 0.2)
T1, T2 = unit((0.3, 1.0)), unit((-0.6, 1.0))
for want1, want2 in ((0.8, 0.3), (0.2, 0.7), (0.5, 0.5)):
    c = cubic(P0, P3, T1, T2, want1, want2)
    for steady, bunched in ((False, 1.2), (True, 1.2), (True, 1.6)):
        samples = [bez(c, (k / 14) ** bunched) for k in range(15)]
        a1, a2 = _oanim.bezier_fit_handle_lengths(P0, P3, T1, T2, samples, steady)
        assert abs(a1 - want1) < 2e-3 and abs(a2 - want2) < 2e-3, ("its own handles back", want1, want2, a1, a2,
                                                                     steady, bunched)

# --- A deformed segment's samples (Mesh Deform's, as test_handles_shown_bent bends them): the best fit --------------
# Searched for over the lengths, the nearest is 0.0031 of the chord away (RMS); Schneider's steps stopped at 0.0052.
D = [(-0.766377, -0.305050), (-0.691389, -0.262543), (-0.613108, -0.213155), (-0.532186, -0.158943),
     (-0.449261, -0.101965), (-0.364983, -0.044275), (-0.279996, 0.018850), (-0.194945, 0.107705),
     (-0.113376, 0.192259), (-0.045497, 0.270639), (0.023860, 0.340971), (0.094773, 0.401383), (0.167321, 0.450000)]
Q0, Q3 = D[0], D[-1]
U1, U2 = unit((0.502974, 0.264830)), unit((-0.240347, -0.138050))
chord = math.dist(Q0, Q3)
a1, a2 = _oanim.bezier_fit_handle_lengths(Q0, Q3, U1, U2, D, True)
got = rms_to(cubic(Q0, Q3, U1, U2, a1, a2), D[1:-1]) / chord
assert got < 0.0034, ("the best fit of the bent segment", got, a1 / chord, a2 / chord)

# --- A handle turned back: thirds; held steady: within the chord ----------------------------------------------------
# Samples bulging the other way from where the handles point.
back = [bez(cubic(P0, P3, T1, T2, -0.4, -0.4), k / 12) for k in range(13)]
a1, a2 = _oanim.bezier_fit_handle_lengths(P0, P3, T1, T2, back, False)
third = math.dist(P0, P3) / 3
assert abs(a1 - third) < 1e-6 and abs(a2 - third) < 1e-6, ("thirds of the chord", a1, a2)
a1, a2 = _oanim.bezier_fit_handle_lengths(P0, P3, T1, T2, back, True)
assert 0 < a1 <= math.dist(P0, P3) and 0 < a2 <= math.dist(P0, P3), ("held within the chord", a1, a2)
far = [bez(cubic(P0, P3, T1, T2, 3.0, 3.0), k / 12) for k in range(13)]
a1, a2 = _oanim.bezier_fit_handle_lengths(P0, P3, T1, T2, far, True)
assert a1 <= math.dist(P0, P3) + 1e-6 and a2 <= math.dist(P0, P3) + 1e-6, ("never longer than the chord", a1, a2)

# --- The edit wire through a Mesh Deform: each bent segment as near its bend as one Bezier can be ------------------
doc.auto_key = True
doc.frame_current = 0
ops.layer.new()
grid = layers.active
grid.name = "Grid"
assert grid.add_primitive("GRID", [(-1, -1), (1, 1)], columns=3, rows=3)
ops.layer.new()
art = layers.active
art.name = "Brow"
art.add_curve([(-0.6, -0.1), (0.0, 0.45), (0.6, -0.05)])
assert ops.object.modifier_add(type="MESH_DEFORM") == {'FINISHED'}
art.modifier_set(0, curve_method="SMOOTH", cage_method="MEAN_VALUE", layer="Grid", shape=grid.shapes[0][0],
                 precision=0.0)
base = [p[:2] for p in art.points]
handles = art.curve_handles(0)
doc.frame_current = 10
for i, p in enumerate(grid.points):
    grid.set_point(i, (p[0] * 1.2 + 0.25 * math.sin(p[1] * 2.0), p[1] + 0.3 * math.sin(p[0] * 2.5)))
doc.frame_current = 11
doc.frame_current = 10
layers.active = art
shown = wm.points_shown(art)
wire = art.evaluated_handles(0, shown=True)
# The best for each segment, searched for over its two lengths (RMS, a share of its chord): 0.0031 and 0.0087.
for s, best in ((0, 0.0031), (1, 0.0087)):
    rest = [base[s], handles[s][2], handles[s + 1][1], base[s + 1]]
    bent = wm.places_shown(art, 0, [bez(rest, k / 24) for k in range(1, 24)])
    c = [shown[s], wire[s][2], wire[s + 1][1], shown[s + 1]]
    got = rms_to(c, bent) / math.dist(shown[s], shown[s + 1])
    assert got < best * 1.1, ("the wire as near its bend as one Bezier can be", s, got, best)

print("bezier fit: ok")
