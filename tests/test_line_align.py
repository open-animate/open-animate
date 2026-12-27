"""Line placement (Shape::line_align, anim/line_align.hh): a closed shape's line drawn inside its wireframe, over it or
outside it, the fill always reaching the line's middle. Inside and Outside move the outline (fill and line together) half
the line's width toward the fill or away from it: a box's corners take a miter, a circle stays round, a ring's hole moves
the other way from its outside, a thinner point moves less, an open line stays on its wireframe, another shape on the
same curve keeps it, a bend tighter than the move holds it short of folding, and a spike's miter is cut off flat on its
outside. Where the line can't fit it never shows past the wireframe on the far side: it fills the room, as wide as drawn
wherever that fits and as wide as the room where it doesn't, so it tapers into a sharp corner's tip and keeps a box's
corners whole, and narrows in a part thinner than the line. The setting is the shape's own (not its material's), only
with its outline on; it is saved, older files' style-level setting taken by each shape, and on a reference its own
override.

Run with:  OpenAnimate --background --python tests/test_line_align.py
"""

import json
import math
import os
import re
import tempfile
import zipfile

import _oanim
import oanim

ops = oanim.ops
TOL = 1e-4


def placed(L, s=0, steps=16):
    runs, cuts = L.shape_placed(s, steps, TOL)
    return runs, cuts


def bounds(pts):
    xs = [p[0] for p in pts]
    ys = [p[1] for p in pts]
    return min(xs), max(xs), min(ys), max(ys)


def near(a, b, tol=2e-3):
    return all(abs(x - y) <= tol for x, y in zip(a, b))


def radial(pts, c=(0.0, 0.0)):
    d = [math.hypot(p[0] - c[0], p[1] - c[1]) for p in pts]
    return min(d), max(d)


def area(pts):
    return 0.5 * sum(pts[i][0] * pts[(i + 1) % len(pts)][1] - pts[(i + 1) % len(pts)][0] * pts[i][1]
                     for i in range(len(pts)))


def inside(poly, p):
    c = False
    for i in range(len(poly)):
        a, b = poly[i], poly[i - 1]
        if (a[1] > p[1]) != (b[1] > p[1]) and p[0] < (b[0] - a[0]) * (p[1] - a[1]) / (b[1] - a[1]) + a[0]:
            c = not c
    return c


def new_layer():
    ops.layer.new()
    return oanim.data.layers.active


# --- A box: Middle as drawn, Inside half the width in, Outside half out, corners mitered --------------------------
L = oanim.data.layers.active
L.add_primitive("BOX", [(0.0, 0.0), (1.0, 1.0)], fill=True)
assert L.shape_style(0)["line_align"] == "MIDDLE", "Middle by default"
L.set_shape_style(0, line_width=0.1)
runs, cuts = placed(L)
assert len(runs) == 1 and cuts == [], (len(runs), cuts)
assert near(bounds(runs[0][0]), (0.0, 1.0, 0.0, 1.0)), "Middle: on the wireframe"
L.set_shape_style(0, line_align="INSIDE")
assert L.shape_style(0)["line_align"] == "INSIDE"
runs, cuts = placed(L)
pts, radii, closed = runs[0]
assert closed and near(bounds(pts), (0.05, 0.95, 0.05, 0.95)), bounds(pts)
assert any(near(p, (0.05, 0.05), 1e-4) for p in pts), "the corner mitered onto the inset corner"
assert all(inside([(0, 0), (1, 0), (1, 1), (0, 1)], p) for p in pts), "Inside stays in the fill"
L.set_shape_style(0, line_align="OUTSIDE")
pts = placed(L)[0][0][0]
assert near(bounds(pts), (-0.05, 1.05, -0.05, 1.05)), bounds(pts)
assert any(near(p, (1.05, 1.05), 1e-4) for p in pts), "the outside corner mitered"
assert L.shape_outline(0, 4)[0] and near(bounds(L.shape_outline(0, 4)[0]), (0.0, 1.0, 0.0, 1.0)), \
    "the wireframe stays where it is"

# Its sides drawn straight with handles of no length (each on its point): each side trimmed at the mitered corners, not
# running on past them (a line read by t eases out of a point with no handle; trimmed by length, it stays straight).
Z = new_layer()
Z.add_curve([(0.0, 0.0), (1.0, 0.0), (1.0, 1.0), (0.0, 1.0)], closed=True, fill=True)
for k, p in enumerate([(0.0, 0.0), (1.0, 0.0), (1.0, 1.0), (0.0, 1.0)]):
    Z.place_handle(Z.curve_count - 1, k, "IN", p, keep_other=True)
    Z.place_handle(Z.curve_count - 1, k, "OUT", p, keep_other=True)
Z.set_shape_style(0, line_width=0.1, line_align="INSIDE")
runs, cuts = placed(Z)
pts = runs[0][0]
assert near(bounds(pts), (0.05, 0.95, 0.05, 0.95), 1e-4), bounds(pts)
assert cuts == [1, 1, 1, 1], ("a straight side moves as one piece", cuts)
assert all(abs(p[0] - 0.05) < 1e-5 or abs(p[0] - 0.95) < 1e-5 or abs(p[1] - 0.05) < 1e-5 or abs(p[1] - 0.95) < 1e-5
           for p in pts), "every place on a side"

# --- A circle stays round, its radius half a width less or more -----------------------------------------------------
C = new_layer()
C.add_primitive("CIRCLE", [(-1.0, -1.0), (1.0, 1.0)], fill=True)
C.set_shape_style(0, line_width=0.2)
lo, hi = radial(C.shape_outline(0, 16)[0])
assert abs(lo - 1.0) < 1e-3 and abs(hi - 1.0) < 1e-3, (lo, hi)
for align, want in (("INSIDE", 0.9), ("OUTSIDE", 1.1)):
    C.set_shape_style(0, line_align=align)
    runs, cuts = placed(C)
    lo, hi = radial(runs[0][0])
    assert abs(lo - want) < 1e-3 and abs(hi - want) < 1e-3, (align, lo, hi)
    assert len(cuts) == 4 and all(1 <= k <= 16 for k in cuts), cuts
    # Each piece within the tolerance: no sample of the moved line further than that from a true circle.
    fine = placed(C, steps=64)[0][0][0]
    assert all(abs(math.hypot(*p) - want) < 4e-4 for p in fine), max(abs(math.hypot(*p) - want) for p in fine)

# --- A ring (Join Fills: the hole Even-Odd): Inside moves the outside in and the hole out, toward the fill ----------
R = new_layer()
R.add_primitive("CIRCLE", [(-1.0, -1.0), (1.0, 1.0)], fill=True)
R.add_primitive("CIRCLE", [(-0.5, -0.5), (0.5, 0.5)], fill=True)
ops.mesh.select_all()
assert ops.mesh.join_fills() == {'FINISHED'}
assert R.shape_count == 1 and R.shape_style(0)["fill_rule"] == "EVEN_ODD", R.shape_count
R.set_shape_style(0, line_width=0.1, line_align="INSIDE")
runs, _ = placed(R)
assert len(runs) == 2, len(runs)
got = sorted(radial(r[0]) for r in runs)
assert abs(got[0][0] - 0.55) < 1e-3 and abs(got[0][1] - 0.55) < 1e-3, got
assert abs(got[1][0] - 0.95) < 1e-3 and abs(got[1][1] - 0.95) < 1e-3, got
R.set_shape_style(0, line_align="OUTSIDE")
got = sorted(radial(r[0]) for r in placed(R)[0])
assert abs(got[0][0] - 0.45) < 1e-3 and abs(got[1][0] - 1.05) < 1e-3, got

# --- A thinner point moves less: half its own width ------------------------------------------------------------------
V = new_layer()
V.add_primitive("BOX", [(0.0, 0.0), (1.0, 1.0)], fill=True)
ops.mesh.select_none()
V.select_points([0])
V.mean_radius = 0.5
corner = next((x, y) for x, y, r in V.shape_widths(0, 4) if abs(r - 0.5) < 1e-6)
V.set_shape_style(0, line_width=0.1, line_align="INSIDE")
pts, radii, _ = placed(V)[0][0]
toward = (0.5 - corner[0], 0.5 - corner[1])
want = (corner[0] + math.copysign(0.025, toward[0]), corner[1] + math.copysign(0.025, toward[1]))
assert any(near(p, want, 1e-4) for p in pts), (corner, want)
assert min(radii) == 0.5 or abs(min(radii) - 0.5) < 1e-6, "the moved line keeps the point's width"

# --- An open line stays on its wireframe; so does a shape sharing the curve that is left Middle ----------------------
O = new_layer()
O.add_curve([(0.0, 0.0), (1.0, 0.0), (1.0, 1.0)])
O.set_shape_style(0, line_width=0.1, line_align="OUTSIDE")
assert placed(O)[0][0][0] == O.shape_outline(0, 16)[0], "an open run has no inside"

# Two shapes on one curve (a fill and a line, as older files have them): the one left Middle keeps the curve. Made by
# copying the shape in a saved file, as nothing in the app makes it.
ops.layer.new()
S2 = oanim.data.layers.active
S2.name = "Shared"
S2.add_curve([(0.0, 0.0), (1.0, 0.0), (1.0, 1.0), (0.0, 1.0)], closed=True, fill=True)
ops.mesh.select_all()
assert ops.mesh.peak() == {'FINISHED'}
folder = tempfile.mkdtemp()
path = os.path.join(folder, "shared.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
with zipfile.ZipFile(path) as z:
    entries = {n: z.read(n) for n in z.namelist()}
saved = json.loads(entries["document.json"])


def layer_json(ls, name):
    for l in ls:
        if l.get("name") == name:
            return l
        found = layer_json(l.get("children", []), name)
        if found:
            return found
    return None


shapes = layer_json(saved["document"]["layers"], "Shared")["drawing"]["shapes"]
copy = json.loads(json.dumps(shapes[0]))
copy.pop("id", None)
copy["name"] = "Line"
shapes.append(copy)
entries["document.json"] = json.dumps(saved).encode()
with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
    for n, data in entries.items():
        z.writestr(n, data)
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}
S2 = next(l for l in oanim.data.layers.all() if l.name == "Shared")
assert S2.shape_count == 2, S2.shape_count
S2.set_shape_style(0, line_width=0.1, line_align="INSIDE")
assert near(bounds(placed(S2, 0)[0][0][0]), (0.05, 0.95, 0.05, 0.95), 1e-4), "the Inside one moved"
assert near(bounds(placed(S2, 1)[0][0][0]), (0.0, 1.0, 0.0, 1.0), 1e-4), "the other shape keeps the curve"
os.remove(path)
os.rmdir(folder)

# --- A bend tighter than the move: held to most of its radius, never folding back ---------------------------------
T = new_layer()
T.add_primitive("CIRCLE", [(-0.05, -0.05), (0.05, 0.05)], fill=True)
T.set_shape_style(0, line_width=0.2, line_align="INSIDE")
pts = placed(T)[0][0][0]
lo, hi = radial(pts)
assert hi < 0.012, ("held inside the bend", lo, hi)
assert area(pts) * area(T.shape_outline(0, 16)[0]) > 0.0, "the moved loop runs the same way round"
T.set_shape_style(0, line_align="OUTSIDE")
lo, hi = radial(placed(T)[0][0][0])
assert abs(lo - 0.15) < 1e-3 and abs(hi - 0.15) < 1e-3, ("outward nothing holds it", lo, hi)

# --- A spike: its miter past four half widths cut off flat ---------------------------------------------------------
P = new_layer()
P.add_curve([(0.0, 0.0), (1.0, 0.0), (0.5, 4.0)], closed=True, fill=True)
ops.mesh.select_all()
assert ops.mesh.peak() == {'FINISHED'}
P.set_shape_style(0, line_width=0.1, line_align="OUTSIDE")
pts = placed(P)[0][0][0]
# A full miter would reach 0.05 / sin(7.1 deg) = 0.40 past the tip; cut off at 4 half widths, it stops at its sides'
# ends (half a width out from the tip, sideways), well short of that.
beyond = max(p[1] for p in pts) - 4.0
assert 0.0 < beyond <= 4.0 * 0.05, beyond
assert sum(1 for p in pts if p[1] > 4.0) >= 2, "two places across the cut, not one mitered point"

# --- Where the line can't fit: never past the wireframe on the far side -------------------------------------------
def to_segment(p, a, b):
    ab = (b[0] - a[0], b[1] - a[1])
    l2 = ab[0] ** 2 + ab[1] ** 2
    t = 0.0 if l2 == 0 else max(0.0, min(1.0, ((p[0] - a[0]) * ab[0] + (p[1] - a[1]) * ab[1]) / l2))
    return math.hypot(p[0] - a[0] - ab[0] * t, p[1] - a[1] - ab[1] * t)


def worst_poke(L, width, s=0):
    """How far the placed line's widest poke past the wireframe goes: at each moved place, its half width there less
    how far it is from the wireframe (0 or less: the line's edge stays on or inside its own side). And how many moved
    places lie on the wrong side of the wireframe."""
    wire = L.shape_outline(s, 64)[0]
    runs = placed(L, s)[0]
    worst, wrong = -1.0, 0
    want_in = L.shape_style(s)["line_align"] == "INSIDE"
    for pts, radii, _ in runs:
        for q, r in zip(pts, radii):
            d = min(to_segment(q, wire[i], wire[(i + 1) % len(wire)]) for i in range(len(wire)))
            worst = max(worst, 0.5 * width * r - d)
            if d > 1e-4 and inside(wire, q) != want_in:
                wrong += 1
    return worst, wrong


def radius_near(L, where, s=0):
    """The placed line's radius at its place nearest `where`."""
    pts, radii, _ = placed(L, s)[0][0]
    i = min(range(len(pts)), key=lambda k: math.hypot(pts[k][0] - where[0], pts[k][1] - where[1]))
    return radii[i], pts[i]


# A tall spike (its tip 14 degrees across): sharper than the four half width miter, whose tip a line's round join
# can't reach into. The line fills the room: it keeps its whole width as long as it fits, then narrows to the room left,
# its sides meeting down the middle into the tip, never poking out past the far side.
S = new_layer()
S.add_curve([(0.0, 0.0), (1.0, 0.0), (0.5, 4.0)], closed=True, fill=True)
ops.mesh.select_all()
assert ops.mesh.peak() == {'FINISHED'}
S.set_shape_style(0, line_width=0.1, line_align="INSIDE")
assert "line_fit" not in S.shape_style(0), ("Solid Tip and the Fit setting are gone", S.shape_style(0))
poke, wrong = worst_poke(S, 0.1)
assert poke < 0.1 * 0.05 and wrong == 0, ("Auto Scale fits into the corner", poke, wrong)
pts = placed(S)[0][0][0]
tip = max(p[1] for p in pts)
assert tip > 4.0 - 0.02, ("the fill reaches down to the tip", tip)
r_tip, _ = radius_near(S, (0.5, 4.0))
assert r_tip < 0.1, ("narrowed to nothing at the tip", r_tip)
# Half a unit below the tip (0.125 across there), the line still fits: its whole width, not narrowed early.
r_mid, q = radius_near(S, (0.5 - 0.125 / 2, 3.5))
assert abs(r_mid - 1.0) < 1e-3, ("as wide as drawn while it fits", r_mid, q)
# 0.2 below the tip (0.05 across) it fills the room: as wide as the circle touching both sides there.
r_room, q = radius_near(S, (0.5, 3.8))
assert abs(0.05 * r_room - 0.025 * math.cos(math.atan(0.5 / 4.0))) < 0.025 * 0.12, ("as wide as the room", r_room, q)
r_base, _ = radius_near(S, (0.5, 0.0))
assert abs(r_base - 1.0) < 1e-3, ("the base is as wide as drawn", r_base)

# An older script's line_fit is taken quietly and changes nothing.
before = placed(S)
S.set_shape_style(0, line_fit="SOLID_TIP")
assert placed(S) == before, "line_fit does nothing now"

# A brushed line narrowed into the spike: its stamps are laid on its setup line kept whole and carried onto the line
# shown, narrowed there, so none is bigger than the line drawn and those near the tip fit the room left.
ops.draw.preset_load(name="Graphite Pencil")
G = new_layer()
G.add_curve([(0.0, 0.0), (1.0, 0.0), (0.5, 4.0)], closed=True, fill=True)
ops.mesh.select_all()
assert ops.mesh.peak() == {'FINISHED'}
for fit in ("AUTO_SCALE",):
    G.set_shape_style(0, line_width=0.1, line_align="INSIDE")
    assert G.shape_style(0)["brush"] == "Graphite Pencil"
    dabs = _oanim.traced_line_stamps(G.id, 0, 0.0)["dabs"]
    biggest = max(max(d[2], d[3]) for d in dabs)
    assert biggest <= 0.05 * 1.05, (fit, "no stamp bigger than the line drawn", biggest)
    near_tip = [max(d[2], d[3]) for d in dabs if d[1] > 3.9]
    # (Their quads reach 0.71 pixels past the stamps, for the picture's taps.)
    room = 0.1 * 0.5 / 4.0 + 0.71 * 2.0 / 1080.0
    assert near_tip and max(near_tip) < room, (fit, "stamps near the tip within the room there", max(near_tip), room)
    # Laid on the line kept whole, as far apart there as along the rest of it (laid on the narrowed line, 82 in the last
    # tenth; here 10).
    assert len(near_tip) <= 15, (fit, "stamps as far apart near the tip as elsewhere", len(near_tip))
ops.draw.preset_load(name="Ink")

# A bar thinner than its line (0.06 tall, the line 0.1 wide): Inside, the line would cross over itself. In both, it
# narrows to the room there (half of 0.06, as near all of it as fits), its sides each on their own side of the middle.
for fit in ("AUTO_SCALE",):
    B = new_layer()
    B.add_primitive("BOX", [(0.0, 0.0), (1.0, 0.06)], fill=True)
    B.set_shape_style(0, line_width=0.1, line_align="INSIDE")
    poke, wrong = worst_poke(B, 0.1)
    assert poke < 0.1 * 0.05 and wrong == 0, (fit, "fits in the bar", poke, wrong)
    r, q = radius_near(B, (0.5, 0.0))
    assert 0.9 * 0.03 < 0.05 * r <= 0.03 * 1.05, (fit, "the room there (as near as fits)", r, q)
    assert q[1] < 0.03 + 1e-4, (fit, "the bottom side's line stays below the middle", q)
    r_end, _ = radius_near(B, (0.0, 0.03))
    assert r_end <= r + 1e-3, (fit, "no wider at the ends", r_end, r)

# A big box fits: every place as wide as drawn, in both.
for fit in ("AUTO_SCALE",):
    W = new_layer()
    W.add_primitive("BOX", [(0.0, 0.0), (1.0, 1.0)], fill=True)
    W.set_shape_style(0, line_width=0.1, line_align="INSIDE")
    radii = placed(W)[0][0][1]
    assert min(radii) > 1.0 - 1e-4, (fit, "a box's corners aren't sharp", min(radii))

# A notch cut sharply into a block (7 degrees across), its line Outside: the notch is outside, where the line goes.
N = new_layer()
N.add_curve([(0.0, 0.0), (1.0, 0.0), (1.0, 1.0), (0.55, 1.0), (0.5, 0.2), (0.45, 1.0), (0.0, 1.0)], closed=True,
            fill=True)
ops.mesh.select_all()
assert ops.mesh.peak() == {'FINISHED'}
N.set_shape_style(0, line_width=0.1, line_align="OUTSIDE")
poke, wrong = worst_poke(N, 0.1)
assert poke < 0.1 * 0.05 and wrong == 0, ("Auto Scale fits into the notch", poke, wrong)
r_notch, _ = radius_near(N, (0.5, 0.2))
assert r_notch < 0.1, ("narrowed into the notch", r_notch)

# Narrowed to the room there, its width runs evenly down the notch, so it is in few pieces however finely it is fitted
# (held only where it would show past the wireframe, it narrows in steps: 48 pieces a side; filling the room, 24).
fine, fine_cuts = N.shape_placed(0, 16, 1e-6)
assert max(fine_cuts) <= 26, ("narrowed evenly down the notch", fine_cuts)


def width_stray(L, width, tol):
    """How far the half width of the line placed within `tol` strays from that of one placed much finer."""
    f_pts, f_radii, _ = L.shape_placed(0, 16, 1e-6)[0][0]
    pts, radii, _ = L.shape_placed(0, 32, tol)[0][0]
    worst = 0.0
    for q, r in zip(pts, radii):
        i = min(range(len(f_pts)), key=lambda k: math.hypot(f_pts[k][0] - q[0], f_pts[k][1] - q[1]))
        best = None
        for j in (i - 1, i):
            a, b = f_pts[j], f_pts[(j + 1) % len(f_pts)]
            l2 = (b[0] - a[0]) ** 2 + (b[1] - a[1]) ** 2
            t = 0.0 if l2 == 0 else max(0.0, min(1.0, ((q[0] - a[0]) * (b[0] - a[0]) +
                                                       (q[1] - a[1]) * (b[1] - a[1])) / l2))
            d = to_segment(q, a, b)
            if best is None or d < best[0]:
                best = (d, f_radii[j] + (f_radii[(j + 1) % len(f_radii)] - f_radii[j]) * t)
        worst = max(worst, 0.5 * width * abs(best[1] - r))
    return worst


# Its width as drawn between its pieces' points follows the narrowing (cut only where each piece fits, the width drawn
# from one to the next strayed 0.003-0.005, as far as a third of the line's own half width in the notch).
for fit in ("AUTO_SCALE",):
    for shape in (S, N):
        stray = width_stray(shape, 0.1, TOL)
        assert stray < 3e-4, (fit, shape.name, "the width drawn follows the narrowing", stray)

# A piece is fitted to the moved line with its ends among its samples: a long ellipse's quarters fit whole (without
# their ends, two of them in two pieces, and the line Inside up to 0.008 off).
Q = new_layer()
Q.add_primitive("CIRCLE", [(-2.0, -0.6), (2.0, 0.6)], fill=True)
Q.set_shape_style(0, line_width=0.3, line_align="OUTSIDE")
assert Q.shape_placed(0, 16, 3e-3)[1] == [1, 1, 1, 1], Q.shape_placed(0, 16, 3e-3)[1]
Q.set_shape_style(0, line_align="INSIDE")
true_line = Q.shape_placed(0, 400, 1e-6)[0][0][0]
off = max(min(math.dist(q, p) for p in true_line) for q in Q.shape_placed(0, 32, 1e-2)[0][0][0])
assert off < 3e-3, ("fitted to the moved line", off)

# --- A tapered line stays smooth, Inside ----------------------------------------------------------------------------
# A crescent tapering to its two corners, its line thin beside the shape. Its room was once read from the wireframe's
# chords, which lie inside a curve by about as much as so thin a line's slack, so every other place narrowed; and each
# moved piece was fitted without its ends among its samples, its handles too long, bowing it toward the wireframe. Both
# showed as lumps. Its middle now runs half its width from the wireframe all round, and its width only dips at the
# corners.
E = new_layer()
E.add_curve([(0.0, 0.0), (0.08, 0.1), (0.16, 0.0), (0.08, 0.088)], closed=True, fill=True)
for k, (h_in, h_out) in enumerate([((0.005, 0.05), (-0.005, 0.06)), ((0.016, 0.1), (0.144, 0.1)),
                                   ((0.165, 0.06), (0.155, 0.05)), ((0.128, 0.088), (0.032, 0.088))]):
    E.place_handle(0, k, "IN", h_in, keep_other=True)
    E.place_handle(0, k, "OUT", h_out, keep_other=True)
for k, r in enumerate([0.1, 1.0, 0.1, 1.0]):
    ops.mesh.select_none()
    E.select_points([k])
    E.mean_radius = r
THIN_W = 0.00121
E.set_shape_style(0, line_width=THIN_W, line_align="INSIDE")
wire = E.shape_outline(0, 256)[0]
thin_runs, thin_cuts = E.shape_placed(0, 8, 2e-6)
(pts, radii, _), = thin_runs
# In few pieces: each fitted to the moved line itself, its ends and the ways it runs there (tilted where its width
# changes), and cut finer only by the corners (fitted to the segment's ways, or without its ends, it took three times
# as many and more).
assert all(k <= 24 for k in thin_cuts), ("the moved line in few pieces", thin_cuts)
half_most = 0.5 * THIN_W
worst = 0.0
for q, r in zip(pts, radii):
    d = min(to_segment(q, wire[i], wire[(i + 1) % len(wire)]) for i in range(len(wire)))
    worst = max(worst, abs(d - 0.5 * THIN_W * r))
assert worst < 0.02 * half_most, ("the middle half its width from the wireframe all round", worst / half_most)
# Its width rises and falls only once each way between the corners: no place narrower than both its neighbours but
# the two corners.
dips = [i for i in range(len(radii))
        if radii[i] + 1e-3 < radii[i - 1] and radii[i] + 1e-3 < radii[(i + 1) % len(radii)]]
assert len(dips) <= 2, ("no narrowing between the corners", len(dips), dips[:8])

# --- What reads shapes as drawn sees the moved line: Select Layer's pick, and the SVG export ------------------------
ops.wm.read_homefile()
K = oanim.data.layers.active
K.add_primitive("BOX", [(0.0, 0.0), (1.0, 1.0)], fill=True)
K.set_shape_style(0, line_width=0.1)
# x = 1.08: past a Middle line's outer edge (1.05), inside an Outside line (1.0 to 1.1).
assert K.id not in [l.id for l in oanim.layers_at((1.08, 0.5))], "Middle: nothing drawn there"
K.set_shape_style(0, line_align="OUTSIDE")
assert K.id in [l.id for l in oanim.layers_at((1.08, 0.5))], "Outside: its line is picked where it is drawn"
K.set_shape_style(0, line_align="INSIDE")
assert K.id not in [l.id for l in oanim.layers_at((1.02, 0.5))], "Inside: nothing past the wireframe"
folder = tempfile.mkdtemp()
widths = {}
for align in ("MIDDLE", "OUTSIDE", "INSIDE"):
    K.set_shape_style(0, line_align=align, fill=(0.95, 0.85, 0.7, 1.0))
    svg = os.path.join(folder, align + ".svg")
    assert ops.export.svg(filepath=svg) == {'FINISHED'}
    paths = re.findall(r'<path d="([^"]*)" fill="#f2d9b3"', open(svg, encoding="utf-8").read())
    assert len(paths) == 1, paths
    xs = [float(v) for v in re.findall(r"-?[0-9.]+", paths[0])[0::2]]
    widths[align] = max(xs) - min(xs)
    # Each side moved straight, its handles in order along it as they were (not fitted past each other).
    at = [float(v) for v in re.findall(r"-?[0-9.]+", paths[0].split("C")[0])]
    for seg in paths[0].split("C")[1:]:
        v = [float(n) for n in re.findall(r"-?[0-9.]+", seg)][:6]
        c1, c2, end = (v[0], v[1]), (v[2], v[3]), (v[4], v[5])
        d = (end[0] - at[0], end[1] - at[1])
        along = lambda q: (q[0] - at[0]) * d[0] + (q[1] - at[1]) * d[1]
        assert 0.0 <= along(c1) <= along(c2) <= along(end) + 1e-6, (align, at, c1, c2, end)
        at = end
    os.remove(svg)
# A straight side moves as one straight piece, its handles as far along it as they were (here 7/10 and 9/10).
ops.wm.read_homefile()
K = oanim.data.layers.active
square = [(0.0, 0.0), (1.0, 0.0), (1.0, 1.0), (0.0, 1.0)]
K.add_curve(square, closed=True, fill=True)
for k, p in enumerate(square):
    before, after = square[k - 1], square[(k + 1) % 4]
    K.place_handle(0, k, "IN", (p[0] + 0.1 * (before[0] - p[0]), p[1] + 0.1 * (before[1] - p[1])), keep_other=True)
    K.place_handle(0, k, "OUT", (p[0] + 0.7 * (after[0] - p[0]), p[1] + 0.7 * (after[1] - p[1])), keep_other=True)
K.set_shape_style(0, line_width=0.1, line_align="OUTSIDE", fill=(0.95, 0.85, 0.7, 1.0))
svg = os.path.join(folder, "reach.svg")
assert ops.export.svg(filepath=svg) == {'FINISHED'}
fills = [d for d in re.findall(r'<path d="([^"]*)" fill="#f2d9b3"', open(svg, encoding="utf-8").read())]
assert len(fills) == 1 and fills[0].count("C") == 4, fills
at = [float(v) for v in re.findall(r"-?[0-9.]+", fills[0].split("C")[0])]
for seg in fills[0].split("C")[1:]:
    v = [float(n) for n in re.findall(r"-?[0-9.]+", seg)][:6]
    reach = [math.hypot(v[k] - at[0], v[k + 1] - at[1]) / math.hypot(v[4] - at[0], v[5] - at[1]) for k in (0, 2)]
    assert near(reach, (0.7, 0.9)), ("its handles as far along it as they were", reach)
    at = v[4:6]
os.remove(svg)
os.rmdir(folder)
px = oanim.data.document.height / 2.0
assert abs(widths["MIDDLE"] - px) < 0.5, widths
assert abs(widths["OUTSIDE"] - 1.1 * px) < 0.5 and abs(widths["INSIDE"] - 0.9 * px) < 0.5, (widths, px)

# --- Saved and opened again; on a reference, its own -----------------------------------------------------------
ops.wm.read_homefile()
L = oanim.data.layers.active
L.name = "Box"
L.add_primitive("BOX", [(0.0, 0.0), (1.0, 1.0)], fill=True)
L.set_shape_style(0, line_width=0.1, line_align="OUTSIDE")
folder = tempfile.mkdtemp()
path = os.path.join(folder, "align.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}
L = next(l for l in oanim.data.layers.all() if l.name == "Box")
assert L.shape_style(0)["line_align"] == "OUTSIDE", "saved"

ops.mesh.select_none()
assert ops.layer.make_reference() == {'FINISHED'}
ref = oanim.data.layers.active
assert ref.shape_style(0)["line_align"] == "OUTSIDE", "a reference follows its original"
ref.set_shape_style(0, line_align="INSIDE")
assert ref.shape_style(0)["line_align"] == "INSIDE"
looks = ref.reference_overrides()["looks"]
assert any(v.get("line_align") == "INSIDE" for v in looks.values()), looks
assert L.shape_style(0)["line_align"] == "OUTSIDE", "the original keeps its own"
assert ops.layer.reference_revert(kind="LOOKS") == {'FINISHED'}
assert ref.shape_style(0)["line_align"] == "OUTSIDE", "reverted: the original's again"
os.remove(path)
os.rmdir(folder)

# --- The shape's own: only with its outline on, not its material's, older files' style-level setting taken ----------
ops.wm.read_homefile()
O = oanim.data.layers.active
O.add_primitive("BOX", [(0.0, 0.0), (1.0, 1.0)], fill=True)
O.set_shape_style(0, line_width=0.1, line_align="INSIDE")
assert near(bounds(placed(O)[0][0][0]), (0.05, 0.95, 0.05, 0.95)), "Inside with its outline on"
# Outline off: no line, so no room kept for one (the fill once shrank by half the width of a line not drawn).
O.set_shape_style(0, has_outline=False)
assert O.shape_style(0)["line_align"] == "INSIDE", "the setting is kept, for when the outline comes back"
assert near(bounds(placed(O)[0][0][0]), (0.0, 1.0, 0.0, 1.0)), ("outline off: on the wireframe", placed(O)[0][0][0])
O.set_shape_style(0, has_outline=True)
assert near(bounds(placed(O)[0][0][0]), (0.05, 0.95, 0.05, 0.95)), "on again: Inside again"

# A material is the look (colours, width, brush), not the placement: linking or editing one leaves each shape's own.
O.add_primitive("BOX", [(2.0, 0.0), (3.0, 1.0)], fill=True)
O.set_shape_style(1, line_width=0.1, line_align="OUTSIDE")
ops.mesh.select_none()
O.select_points([0, 1, 2, 3])
assert ops.material.new(name="Ink") == {'FINISHED'}
assert "line_align" not in next(m for m in oanim.data.materials if m["name"] == "Ink"), "a material has no placement"
ops.mesh.select_none()
O.select_points([4, 5, 6, 7])
assert ops.material.assign(material="Ink") == {'FINISHED'}
assert O.shape_material(1) == "Ink"
assert O.shape_style(1)["line_align"] == "OUTSIDE", "linking keeps the shape's own placement"
assert O.shape_style(0)["line_align"] == "INSIDE"
O.set_shape_style(0, line_align="MIDDLE", line=(0.0, 0.0, 1.0, 1.0))
assert O.shape_style(1)["line"][2] == 1.0, "the material's colour spreads"
assert O.shape_style(1)["line_align"] == "OUTSIDE", "its placement doesn't"

# An older file: placement in each shape's style (its material's, when linked), the material's own copy too. Each
# shape takes what it showed; the material's is dropped; a Solid Tip fit reads as the only fit there is now.
folder = tempfile.mkdtemp()
path = os.path.join(folder, "old_align.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
with zipfile.ZipFile(path) as z:
    entries = {n: z.read(n) for n in z.namelist()}
doc_name = next(n for n in entries if n.endswith(".json") and b'"shapes"' in entries[n])
doc = json.loads(entries[doc_name])


def walk(node):
    if isinstance(node, dict):
        if "shapes" in node and isinstance(node["shapes"], list):
            for sh in node["shapes"]:
                if isinstance(sh, dict) and "style" in sh:
                    align = sh.pop("line_align", "MIDDLE")
                    sh["style"]["line_align"] = align
                    moved.append(align)
                    sh["style"]["line_fit"] = "SOLID_TIP"
        for v in node.values():
            walk(v)
    elif isinstance(node, list):
        for v in node:
            walk(v)


moved = []
walk(doc)
assert sorted(moved) == ["MIDDLE", "OUTSIDE"], ("the file's two shapes, written the old way", moved)
for m in doc.get("materials", []):
    m["style"]["line_align"] = "INSIDE"
entries[doc_name] = json.dumps(doc).encode()
with zipfile.ZipFile(path, "w") as z:
    for n, data in entries.items():
        z.writestr(n, data)
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}
O = oanim.data.layers.active
assert O.shape_style(0)["line_align"] == "MIDDLE" and O.shape_style(1)["line_align"] == "OUTSIDE",     ("each shape keeps what it showed", O.shape_style(0)["line_align"], O.shape_style(1)["line_align"])
assert O.shape_material(1) == "Ink", "still linked"
assert near(bounds(placed(O, 1)[0][0][0]), (1.95, 3.05, -0.05, 1.05)), "Outside as before"
os.remove(path)
os.rmdir(folder)

# --- A bend that ends in a corner keeps its whole line --------------------------------------------------------------
# (The corner's trim, shared out along the bend the way it lies at the corner, pushed the line back over the wireframe,
# and it was narrowed to nothing to fit.)
for op, sign in (("INTERSECT", 1.0), ("SUBTRACT", -1.0)):
    for align, out in (("INSIDE", -1.0), ("OUTSIDE", 1.0)):
        L = new_layer()
        L.add_primitive("BOX", [(-0.5, -0.4), (0.5, 0.4)], fill=True)
        L.add_primitive("CIRCLE", [(-0.6, -0.225), (0.3, 0.675)], fill=True)
        for i in (0, 1):
            L.set_shape_style(i, has_outline=True, line_width=0.03, line_align=align)
        ids = list(L.shape_ids)
        assert ops.mesh.shape_parent_set(shape=str(ids[1]), parent=str(ids[0])) == {"FINISHED"}
        ops.mesh.shape_op_set(shape=str(ids[1]), op=op)
        runs, cuts = placed(L)
        # (Those on the circle, away from its corners with the box.)
        arc = [(p, w) for run in runs for p, w in zip(run[0], run[1])
               if -0.45 < p[0] and p[1] < 0.35 and abs(math.hypot(p[0] + 0.15, p[1] - 0.225) - 0.45) < 0.03]
        assert len(arc) > 20, len(arc)
        far = [math.hypot(p[0] + 0.15, p[1] - 0.225) for p, w in arc]
        assert near((min(far), max(far)), (0.45 + 0.015 * sign * out,) * 2, 1e-3), (op, align, min(far), max(far))
        assert min(w for p, w in arc) > 0.99 * max(w for p, w in arc), (op, align, min(w for p, w in arc))
# A corner folded nearly shut doesn't send its line far away, and a long bend beside a sharp corner stays whole.
L = new_layer()
pts = [(0.0, 0.0), (0.8, 0.1), (0.7, 0.6)]
L.add_curve(pts, closed=True, fill=True)
L.set_shape_style(0, has_outline=True, line_width=0.03)
for i, side, to in ((0, "OUT", (0.3, 0.25)), (0, "IN", (0.29, 0.262)), (1, "OUT", (0.95, 0.3)), (2, "IN", (0.9, 0.5))):
    L.place_handle(0, i, side, to, keep_other=True)
wire = bounds(placed(L)[0][0][0])
for align in ("INSIDE", "OUTSIDE"):
    L.set_shape_style(0, line_align=align)
    box = bounds(placed(L)[0][0][0])
    assert all(abs(a - b) < 0.07 for a, b in zip(box, wire)), (align, box, wire)

# --- Beside a corner on a bend a line is narrowed only where it must be ----------------------------------------------
# (Width, points, handles, and the most of its places that may be: small loops at sharp corners do narrow it.)
SHAPES = (
    (0.03,
     [(0.42, 0.09), (-0.06, 0.49), (-0.69, 0.08), (-0.1, -0.55)],
     [(0, "OUT", (0.38, -0.07)), (1, "IN", (0.05, 0.46)), (2, "OUT", (-0.83, -0.0)), (2, "IN", (-0.9, 0.14)),
      (3, "OUT", (0.09, -0.61))],
     0.03),
    (0.06,
     [(0.84, 0.01), (0.45, 0.69), (-0.17, 0.56), (-0.34, 0.28), (-0.73, -0.26), (-0.09, -0.42), (0.45, -0.67)],
     [(0, "OUT", (0.98, -0.13)), (0, "IN", (0.96, -0.03)), (1, "IN", (0.25, 0.83)), (2, "OUT", (-0.24, 0.44)),
      (3, "IN", (-0.45, 0.41)), (4, "OUT", (-0.49, -0.1)), (5, "OUT", (-0.25, -0.24)), (5, "IN", (0.1, -0.57)),
      (6, "OUT", (0.64, -0.44)), (6, "IN", (0.49, -0.65))],
     0.06),
    (0.01,
     [(0.52, -0.04), (0.11, 0.54), (-0.58, 0.03), (0.09, -0.76)],
     [(0, "IN", (0.51, 0.17)), (2, "OUT", (-0.42, -0.03)), (3, "OUT", (-0.13, -0.89)), (3, "IN", (0.29, -0.75))],
     0.4),
)
for width, pts, handles, most in SHAPES:
    L = new_layer()
    L.add_curve(pts, closed=True, fill=True)
    for i, side, to in handles:
        L.place_handle(0, i, side, to, keep_other=True)
    L.set_shape_style(0, has_outline=True, line_width=width, line_align="MIDDLE")
    wire = [p for run in L.shape_placed(0, 60, 1e-4)[0] for p in run[0]]
    L.set_shape_style(0, line_align="INSIDE")
    half, looked, needless = width / 2, 0, 0
    for run in L.shape_placed(0, 12, 1e-4)[0]:
        for p, w in list(zip(run[0], run[1]))[::3]:
            looked += 1
            if 0.0 < w < 0.8 * max(run[1]):
                foot = min(wire, key=lambda q: math.dist(p, q))
                far = math.dist(p, foot) or 1.0
                whole = [foot[a] + (p[a] - foot[a]) / far * half for a in (0, 1)]
                needless += min(math.dist(whole, q) for q in wire) > half * 0.985
    print("needlessly narrow:", needless, "of", looked)
    assert needless <= most * looked, ("narrowed where its whole width fits", needless, looked)

# --- A long straight side keeps its whole line up to its corners -------------------------------------------------------
# (The room at a corner was read as none where the side's next place looked at was past it, and the whole side was
# narrowed for it: a plain tall box had no line down its long sides.)
for w, h, width in ((0.4, 1.4, 0.008), (0.3, 1.2, 0.02), (1.4, 0.9, 0.02), (0.3, 0.62, 0.01)):
    for align, way in (("INSIDE", -1), ("OUTSIDE", 1)):
        L = new_layer()
        L.add_primitive("BOX", [(-w / 2, -h / 2), (w / 2, h / 2)], fill=True)
        L.set_shape_style(0, has_outline=True, line_width=width, line_align=align)
        run = placed(L)[0][0]
        out = way * width / 2
        assert near(bounds(run[0]), (-w / 2 - out, w / 2 + out, -h / 2 - out, h / 2 + out), 1e-5), (w, h, align, bounds(run[0]))
        assert min(run[1]) > 0.999, (w, h, align, min(run[1]))
# Where a corner narrows the line, both sides of it end at one width (one side's kept its own: it swelled there).
N.set_shape_style(0, line_align="OUTSIDE")
cuts = placed(N)[1]
assert cuts == [cuts[0]] + cuts[:0:-1] or cuts[1:] == cuts[:0:-1] or cuts == cuts[::-1], ("the same both sides", cuts)

# --- A line in a thin shape folded over itself stays beside it --------------------------------------------------------------
# (A part of it that folds back got handles longer than all of the shape: it shot far out of the picture.)
for width, pts, handles in (
        (0.03, [(-0.6, 0.0), (-0.1768653, 0.0705528),
                (0.6, -0.0319262), (0.0094262, -0.0705528)],
         [((-0.5954027, -0.1839915), (-0.6799414, -0.0054111)),
          ((-0.3055395, 0.0683611), (0.0581792, 0.0745563)),
          ((0.4908268, 0.0363704), (0.5941557, -0.2093807)),
          ((-0.0955786, -0.1549219), (0.152946, -0.0456928))]),):
    L = new_layer()
    L.add_curve(pts, closed=True, fill=True)
    for i, (back, on) in enumerate(handles):
        L.place_handle(0, i, "IN", back, keep_other=True)
        L.place_handle(0, i, "OUT", on, keep_other=True)
    L.set_shape_style(0, has_outline=True, line_width=width, line_align="INSIDE")
    box = bounds([p for run in placed(L)[0] for p in run[0]])
    print("a thin shape's line:", [round(v, 3) for v in box])
    assert max(abs(v) for v in box) < 0.8, ("shot off the shape", box)

# --- A shape squeezed flat has no inside for a line ----------------------------------------------------------------------
for height, most in ((0.0002, 0.02), (0.0, 0.0)):
    L = new_layer()
    L.add_curve([(-0.4, 0.0), (0.4, 0.0), (0.4, height), (-0.4, height)], closed=True, fill=True)
    L.select_points(range(4), True)
    ops.mesh.peak()
    L.set_shape_style(0, has_outline=True, line_width=0.02, line_align="INSIDE")
    widest = max((w for run in placed(L)[0] for w in run[1]), default=0.0)
    assert widest <= most + 1e-6, ("a shape closing shut", height, widest)
# (Small, turned, and away from the middle too, where its places are only as near one line as they can be told apart.)
for k in range(12):
    turn, x, y, size = 0.5 * k, 3.0 - 0.4 * k, 1.7 - 0.3 * k, 0.1
    ends = [(x + math.cos(turn) * v, y + math.sin(turn) * v) for v in (-size / 2, size / 2)]
    L = new_layer()
    L.add_curve([ends[0], ends[1], ends[1], ends[0]], closed=True, fill=True)
    L.select_points(range(4), True)
    ops.mesh.peak()
    L.set_shape_style(0, has_outline=True, line_width=0.04, line_align="INSIDE")
    assert max((w for run in placed(L)[0] for w in run[1]), default=0.0) <= 1e-6, ("a small flat shape", k)

print("line align OK")
