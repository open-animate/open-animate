"""The Envelope methods: Curve Deform's Envelope on an open line (always Standard), Cage Deform's on a loop (Standard,
Blended and Seamless), and the lines an Envelope draws by their edges. What each promises, not numbers measured once:

- At rest nothing moves.
- The whole shape moved moves the drawing rigidly; turned, Standard and Seamless turn the drawing with it, while
  Blended only carries it (a blend of how the places along the shape move: a point on the shape still goes with it).
- A local push (one side bent out by its handles) moves what is near it more than what is far.
- A point on the shape goes exactly where the shape takes it, at a corner too.
- No NaNs where the shape's points fall on each other, at rest or now, or where the whole shape falls to a point.
- Standard and Seamless keep a point's offset from the shape, turned with it: a point off a bent side lands as far off
  the bent curve, along its normal; past an open line's end the line runs on straight.
- Past a corner Seamless turns what lies between the two sides' normals from the one side's turn to the other's;
  Standard turns a point by its own band's chord, even outside a bend where the band before's is as near.
- Blended is smooth (no seams, across the outline or inside a bend where Standard tears), Post-Blend changes how local
  it is, and Pre-Blend evens it out (a point on the shape no longer exactly on it, the drawing going with the shape as
  a whole at the top).
- Lines drawn by their edges (Shape::line_edges, evaluated_line_edges): a bent line's band stays about as wide as the
  line.
- A large drawing bends in a time near Mean Value's.

(Influence, which limited what Standard reached, was taken out with Capsule on 2026-12-08: test_envelope_retired.py
checks an old file's Influence reaches everywhere.)

Run with:  OpenAnimate --background --python tests/test_envelope_methods.py
"""

import math
import os
import time

import oanim

ops = oanim.ops
doc = oanim.data.document
layers = oanim.data.layers
METHODS = ("STANDARD", "BLENDED", "SEAMLESS")
doc.frame_current = 0


def new_layer(name):
    ops.layer.new()
    layer = layers.active
    layer.name = name
    return layer


def third(a, b):
    return (a[0] + (b[0] - a[0]) / 3, a[1] + (b[1] - a[1]) / 3)


def pose(layer, points, closed):
    """The shape's points, straight between them (each handle a third of the way to its neighbour), so a segment runs
    evenly in t."""
    n = len(points)
    for i, p in enumerate(points):
        layer.set_point(i, p)
    for i, p in enumerate(points):
        if closed or i > 0:
            layer.place_handle(0, i, "IN", third(p, points[i - 1]), keep_other=True)
        if closed or i + 1 < n:
            layer.place_handle(0, i, "OUT", third(p, points[(i + 1) % n]), keep_other=True)


def shape_layer(name, points, closed):
    layer = new_layer(name)
    layer.add_curve(points, closed=closed)
    pose(layer, points, closed)
    return layer


def bent_by(shape, name, points, kind="CAGE_DEFORM", method="STANDARD", width=0.0, **settings):
    art = new_layer(name)
    art.add_curve(points)
    art.set_shape_style(0, line_width=width)
    assert ops.object.modifier_add(type=kind) == {'FINISHED'}
    args = dict(layer=shape.name, shape=shape.shapes[0][0], precision=0.0)
    if kind == "CAGE_DEFORM":
        args.update(cage_method="ENVELOPE", envelope_method=method)
    else:
        args.update(curve_method="ENVELOPE")
    args.update(settings)
    art.modifier_set(0, **args)
    assert art.modifiers[0]["kind"] == "Envelope", art.modifiers[0]
    return art


def evaluated(art, **settings):
    if settings:
        art.modifier_set(0, **settings)
    return art.evaluated()[0]


def worst(a, b):
    return max(math.dist(p, q) for p, q in zip(a, b))


def worst_jump(points):
    return max(math.dist(a, b) for a, b in zip(points, points[1:]))


def finite(points):
    return all(math.isfinite(v) for p in points for v in p)


def bezier(c, t):
    u = 1.0 - t
    return tuple(c[0][k] * u ** 3 + 3 * c[1][k] * u * u * t + 3 * c[2][k] * u * t * t + c[3][k] * t ** 3 for k in range(2))


def bezier_way(c, t):
    u = 1.0 - t
    d = tuple(3 * (c[1][k] - c[0][k]) * u * u + 6 * (c[2][k] - c[1][k]) * u * t + 3 * (c[3][k] - c[2][k]) * t * t
              for k in range(2))
    length = math.hypot(*d)
    return (d[0] / length, d[1] / length)


def moved(points, fn):
    return [fn(p) for p in points]


def turned_about(c, angle, move=(0.0, 0.0)):
    co, si = math.cos(angle), math.sin(angle)
    return lambda p: (c[0] + co * (p[0] - c[0]) - si * (p[1] - c[1]) + move[0],
                      c[1] + si * (p[0] - c[0]) + co * (p[1] - c[1]) + move[1])


# --- Cage Deform's Envelope on a loop -------------------------------------------------------------------------------
SQ = [(-0.3, -0.3), (0.3, -0.3), (0.3, 0.3), (-0.3, 0.3)]
cage = shape_layer("Square", SQ, True)
inside = [(x * 0.06, y * 0.06) for x in range(-4, 5) for y in range(-4, 5)]
ring = [(0.55 * math.cos(a), 0.55 * math.sin(a)) for a in (math.tau * k / 48 for k in range(48))]
# On the sides at fractions along them (t, straight handles running evenly), and the corners themselves.
on_shape = [(SQ[s][0] + (SQ[(s + 1) % 4][0] - SQ[s][0]) * k / 10, SQ[s][1] + (SQ[(s + 1) % 4][1] - SQ[s][1]) * k / 10)
            for s in range(4) for k in range(10)]
# 0.05 outside the right side, at fractions along it.
off_right = [(0.35, -0.3 + 0.6 * k / 10) for k in range(1, 10)]
# Past the right side's two corners, between the normals of the sides that meet there.
past_corners = [(0.4, -0.35), (0.5, -0.5), (0.35, -0.6), (0.6, -0.4), (0.7, -0.7),
                (0.35, 0.4), (0.5, 0.5), (0.6, 0.35), (0.4, 0.6), (0.7, 0.7)]
arts = {}
for method in METHODS:
    arts[method] = {
        "inside": bent_by(cage, "Inside " + method, inside, method=method),
        "ring": bent_by(cage, "Ring " + method, ring, method=method),
        "on": bent_by(cage, "On " + method, on_shape, method=method),
        "off": bent_by(cage, "Off " + method, off_right, method=method),
        "corner": bent_by(cage, "Corner " + method, past_corners, method=method),
    }
drawn = {"inside": inside, "ring": ring, "on": on_shape, "off": off_right, "corner": past_corners}

# At rest nothing moves.
for method in METHODS:
    for key, art in arts[method].items():
        got = evaluated(art)
        assert worst(got, drawn[key]) < 1e-5, ("rest", method, key, worst(got, drawn[key]))

# Moved as a whole, and turned as a whole: the drawing goes rigidly with it, inside and out.
for frame, fn in ((5, lambda p: (p[0] + 0.2, p[1] - 0.1)), (6, turned_about((0.1, 0.05), math.radians(35), (0.05, 0.0))),
                  (7, turned_about((0.0, 0.0), math.radians(180)))):
    doc.frame_current = frame
    pose(cage, moved(SQ, fn), True)
    for method in METHODS:
        for key, art in arts[method].items():
            got, want = evaluated(art), moved(drawn[key], fn)
            if method == "BLENDED" and frame != 5:
                # Turned, Blended moves each point by the blend of the places' moves, which no turn is.
                assert finite(got), ("turned", frame, method, key)
                if key == "on":
                    assert worst(got, want) < 1e-4, ("on the shape, turned", frame, key, worst(got, want))
                elif key == "inside" and frame == 6:
                    assert worst(got, want) > 1e-3, ("Blended carries, never turns", frame, key, worst(got, want))
                continue
            assert worst(got, want) < 1e-4, ("rigid", frame, method, key, worst(got, want))

# The right side bent out by its handles (a local push).
doc.frame_current = 8
pose(cage, SQ, True)
right = [SQ[1], (0.45, -0.1), (0.45, 0.1), SQ[2]]
cage.place_handle(0, 1, "OUT", right[1], keep_other=True)
cage.place_handle(0, 2, "IN", right[2], keep_other=True)
want_on = []
for p in on_shape:
    want_on.append(bezier(right, (p[1] + 0.3) / 0.6) if abs(p[0] - 0.3) < 1e-9 and abs(p[1]) < 0.3 - 1e-9 else p)
for method in METHODS:
    got = evaluated(arts[method]["on"])
    assert finite(got) and worst(got, want_on) < 1e-5, ("on the shape, exactly", method, worst(got, want_on))
    got = evaluated(arts[method]["inside"])
    # Nearest the bent side (not its corners, which the top and bottom sides hold as near).
    near = [math.dist(g, p) for g, p in zip(got, inside) if p[0] > 0.2 and abs(p[1]) < 0.15]
    far = [math.dist(g, p) for g, p in zip(got, inside) if p[0] < -0.2]
    assert min(near) > 3 * max(far) and min(near) > 0.01, ("a push moves what is near most", method, min(near),
                                                           max(far))
# Standard and Seamless: a point off the side keeps its distance out, along the bent curve's normal there. Seamless
# exactly; Standard turns each band of the line by its first chord (as the method's reference cases do), so as far out
# but a band's turn off the normal.
want_off = []
for p in off_right:
    t = (p[1] + 0.3) / 0.6
    b, w = bezier(right, t), bezier_way(right, t)
    want_off.append((b[0] + w[1] * 0.05, b[1] - w[0] * 0.05))
bent_side = [bezier(right, k / 4000) for k in range(4001)]
for method in ("STANDARD", "SEAMLESS"):
    got = evaluated(arts[method]["off"])
    near = 1e-3 if method == "STANDARD" else 1e-4
    assert worst(got, want_off) < near, ("offset kept along the normal", method, worst(got, want_off))
    out = [min(math.dist(g, q) for q in bent_side) for g in got]
    assert max(abs(o - 0.05) for o in out) < 1e-5, ("as far out from the bent side", method, out)
# Seamless past a corner: what lies between the two sides' normals there turns about the corner, from the one side's
# turn to the other's by how far across it is. A frame holds only what is behind the next frame's normal: else the
# frames just before the corner, whose chords end there, are as near as the corner's own and take what is past it,
# turning it with the side before alone (by up to 0.18 here).
bottom = [SQ[0], third(SQ[0], SQ[1]), third(SQ[1], SQ[0]), SQ[1]]
top = [SQ[2], third(SQ[2], SQ[3]), third(SQ[3], SQ[2]), SQ[3]]
right_rest = [SQ[1], third(SQ[1], SQ[2]), third(SQ[2], SQ[1]), SQ[2]]


def turn_from(a, b):
    return math.atan2(a[0] * b[1] - a[1] * b[0], a[0] * b[0] + a[1] * b[1])


want_corner = []
for p in past_corners:
    # Each side at rest and now: the bottom and top stay, the right is bent.
    before, after = ((bottom, bottom), (right_rest, right)) if p[1] < 0 else ((right_rest, right), (top, top))
    corner = before[0][3]
    way_a, way_b = bezier_way(before[0], 1.0), bezier_way(after[0], 0.0)
    turn_a, turn_b = turn_from(way_a, bezier_way(before[1], 1.0)), turn_from(way_b, bezier_way(after[1], 0.0))
    off = (p[0] - corner[0], p[1] - corner[1])
    ua, ub = off[0] * way_a[0] + off[1] * way_a[1], off[0] * way_b[0] + off[1] * way_b[1]
    assert ua >= 0.0 > ub, ("between the normals", p)
    want_corner.append(turned_about(corner, turn_a + (turn_b - turn_a) * ua / (ua - ub))(p))
got = evaluated(arts["SEAMLESS"]["corner"])
assert worst(got, want_corner) < 1e-5, ("past a corner, turned across it", worst(got, want_corner))

# Blended: smooth everywhere, across the outline too, where the sides share and the push fades.
across = [(-0.5 + k / 600, 0.1) for k in range(601)]
smooth = bent_by(cage, "Across", across, method="BLENDED")
got = evaluated(smooth)
steps = [math.dist(a, b) for a, b in zip(got, got[1:])]
step = 1 / 600
assert finite(got) and max(steps) < 3 * step, ("no seam", max(steps), step)
# Its stretch changes smoothly too (no crease): neighbouring steps differ little, and how much they differ changes
# smoothly (a crease is a jump in it). Near the pushed side the stretch falls off quickly (the blend's measured power
# is low enough that the push stays close to the side), so steps there differ by up to about a twentieth of a step.
changes = [b - a for a, b in zip(steps, steps[1:])]
assert max(abs(c) for c in changes) < 0.1 * step, ("no crease", max(abs(c) for c in changes) / step)
assert max(abs(a - b) for a, b in zip(changes, changes[1:])) < 0.03 * step, "no crease"
for method in METHODS:
    arts[method]["on"].modifier_set(0, envelope_method=method)

# Post-Blend and Pre-Blend, with the right side pushed in by a fifth of the cage, straight.
doc.frame_current = 10
pose(cage, [(-0.3, -0.3), (0.18, -0.3), (0.18, 0.3), (-0.3, 0.3)], True)
probe = bent_by(cage, "Probe", [(0.15, 0.0), (-0.15, 0.0), (0.3, 0.1)], method="BLENDED")
share = {}
for post in (-10.0, 0.0, 10.0):
    got = evaluated(probe, post_blend=post)
    assert finite(got)
    share[post] = ((0.15 - got[0][0]) / 0.12, (-0.15 - got[1][0]) / 0.12)
    assert abs(got[2][0] - 0.18) < 1e-5, ("on the shape exactly, whatever the Post-Blend", post, got[2])
assert share[-10.0][0] < share[0.0][0] - 0.01 < share[10.0][0] - 0.02, ("Post-Blend: the near side leads more", share)
assert share[-10.0][1] > share[0.0][1] + 0.01 > share[10.0][1] + 0.02, ("Post-Blend: the far side less", share)
probe.modifier_set(0, post_blend=0.0)
on_pre = []
for pre in (0.0, 2.0, 100.0):
    got = evaluated(probe, pre_blend=pre)
    assert finite(got)
    on_pre.append(abs(got[2][0] - 0.18))
assert on_pre[0] < 1e-5 < 1e-3 < on_pre[1], ("Pre-Blend: a point on the shape shares with places near it", on_pre)
# At the top, the shape's move as a whole alone: what is moved besides evens out to nothing.
got = evaluated(probe, pre_blend=100.0)
whole = (0.15 - got[0][0]) / 0.12, (-0.15 - got[1][0]) / 0.12
assert abs((whole[0] - 0.5) + (whole[1] - 0.5)) < 0.01 and abs(whole[0] - whole[1]) < 0.3, whole
probe.modifier_set(0, pre_blend=0.0)

# Inside a bend, where Standard tears, Blended and Seamless don't: an L-shaped band, its upright arm turned.
doc.frame_current = 0
REST_L = [(-0.6, -0.1), (0.1, -0.1), (0.1, 0.6), (0.0, 0.6), (0.0, 0.0), (-0.6, 0.0)]
BENT_L = [(-0.6, -0.1), (0.1, -0.1), (0.4, 0.6), (0.3, 0.6), (0.0, 0.0), (-0.6, 0.0)]
l_shape = shape_layer("L", REST_L, True)
across_bend = [(-0.45 + 0.3 * k / 400, 0.3) for k in range(401)]
bend = bent_by(l_shape, "Bend", across_bend)
doc.frame_current = 8
pose(l_shape, BENT_L, True)
bend_step = 0.3 / 400
assert worst_jump(evaluated(bend, envelope_method="STANDARD")) > 0.03, "Standard tears where the arms tie"
for method in ("BLENDED", "SEAMLESS"):
    got = evaluated(bend, envelope_method=method)
    assert finite(got) and worst_jump(got) < 5 * bend_step, (method, worst_jump(got), bend_step)

# --- Points that fall on each other --------------------------------------------------------------------------------
doc.frame_current = 0
PENTA = [(-0.3, -0.3), (0.3, -0.3), (0.3, 0.3), (0.3, 0.3), (-0.3, 0.3)]
penta = new_layer("Penta")
penta.add_curve(PENTA, closed=True)
sample = inside + ring + on_shape
odd = {m: bent_by(penta, "Odd " + m, sample, method=m) for m in METHODS}
for method, art in odd.items():
    got = evaluated(art)
    assert finite(got) and worst(got, sample) < 1e-5, ("two points on one place at rest", method)
for frame, points in ((3, [(-0.3, -0.3), (0.2, -0.2), (0.2, -0.2), (0.3, 0.3), (-0.3, 0.3)]),
                      (4, [(0.1, 0.1)] * 5), (5, [(-0.3, -0.3), (0.3, -0.3), (0.3, -0.3), (0.3, -0.3), (-0.3, -0.3)])):
    doc.frame_current = frame
    for i, p in enumerate(points):
        penta.set_point(i, p)
    for method, art in odd.items():
        assert finite(evaluated(art)), ("no NaN", frame, method)

# --- Curve Deform's Envelope on an open line (always Standard) -----------------------------------------------------
doc.frame_current = 0
LINE = [(-0.6, 0.0), (0.0, 0.0), (0.6, 0.0)]
line = shape_layer("Line", LINE, False)
along = [(-0.5 + k * 0.05, 0.1) for k in range(21)] + [(-0.3, -0.05), (0.8, 0.0), (0.8, 0.1), (-0.8, 0.05)]
on_line = [(-0.6 + 1.2 * k / 24, 0.0) for k in range(25)]
follower = bent_by(line, "Along", along, kind="CURVE_DEFORM")
on_follower = bent_by(line, "On line", on_line, kind="CURVE_DEFORM")
assert worst(evaluated(follower), along) < 1e-5 and worst(evaluated(on_follower), on_line) < 1e-5, "rest"
for frame, fn in ((3, lambda p: (p[0] - 0.1, p[1] + 0.2)), (4, turned_about((0.2, -0.1), math.radians(-50)))):
    doc.frame_current = frame
    pose(line, moved(LINE, fn), False)
    for art, points in ((follower, along), (on_follower, on_line)):
        assert worst(evaluated(art), moved(points, fn)) < 1e-4, ("rigid", frame, art.name)
# The right half lifted at its end: the left half stays, the right turns, and past the end the line runs on straight.
doc.frame_current = 6
lifted = [(-0.6, 0.0), (0.0, 0.0), (0.5, 0.3)]
pose(line, lifted, False)
got = evaluated(follower)
for g, p in zip(got, along):
    if p[0] < -0.05 and p[0] > -0.6:
        assert math.dist(g, p) < 1e-5, ("the left half stays", p, g)
way = ((0.5 - 0.0) / math.hypot(0.5, 0.3), 0.3 / math.hypot(0.5, 0.3))
normal = (-way[1], way[0])
for beyond, side in ((got[len(along) - 3], 0.0), (got[len(along) - 2], 0.1)):
    want = (0.5 + way[0] * 0.2 + normal[0] * side, 0.3 + way[1] * 0.2 + normal[1] * side)
    assert math.dist(beyond, want) < 1e-4, ("past the end, straight on", beyond, want)
before = got[len(along) - 1]
assert math.dist(before, (-0.8, 0.05)) < 1e-5, ("before the start too", before)
# Points on the line land on it: the right half's are on its straight segment, as far along.
for g, p in zip(evaluated(on_follower), on_line):
    want = p if p[0] <= 0.0 else (p[0] / 0.6 * 0.5, p[0] / 0.6 * 0.3)
    assert math.dist(g, want) < 1e-5, ("on the line, exactly", p, g, want)

# A band holds only what is behind the next band's start. Outside a bend the line across the shape at each band's start
# (square to the chord before it) fans out, so a point just past one there is as near the band before's chord (at its
# end) as its own band's (at its start): the band before must not take it, or it turns by that band's chord. A half
# circle straightened, its chords turning a 256th of a half turn from band to band, and points out along the line
# across the shape just past a band's start: each goes where that place goes, turned as the chord into it turns.
doc.frame_current = 0
ARC_R = 0.3
arc_rest = [(-ARC_R, 0.0), (-ARC_R, 4 * ARC_R / 3), (ARC_R, 4 * ARC_R / 3), (ARC_R, 0.0)]
arc_now = [(-0.7, -0.2), (-0.7 + 1.4 / 3, -0.2), (0.7 - 1.4 / 3, -0.2), (0.7, -0.2)]
half_circle = new_layer("Half circle")
half_circle.add_curve([arc_rest[0], arc_rest[3]], closed=False)
half_circle.place_handle(0, 0, "OUT", arc_rest[1], keep_other=True)
half_circle.place_handle(0, 1, "IN", arc_rest[2], keep_other=True)


def band_chord(c, m):
    a, b = bezier(c, (m - 1) / 256), bezier(c, m / 256)
    return ((b[0] - a[0]) / math.dist(a, b), (b[1] - a[1]) / math.dist(a, b))


fanned, fanned_want = [], []
for m in (40, 100, 128, 129, 170, 215):
    at, c, c_now = bezier(arc_rest, m / 256), band_chord(arc_rest, m), band_chord(arc_now, m)
    turn = math.atan2(c[0] * c_now[1] - c[1] * c_now[0], c[0] * c_now[0] + c[1] * c_now[1])
    for out in (0.05, 0.15, 0.3):
        off = (out * -c[1] + 1e-5 * c[0], out * c[0] + 1e-5 * c[1])
        fanned.append((at[0] + off[0], at[1] + off[1]))
        place = turned_about((0.0, 0.0), turn, bezier(arc_now, m / 256))(off)
        fanned_want.append(place)
fanned_art = bent_by(half_circle, "Fanned", fanned, kind="CURVE_DEFORM", even_spacing=False)
doc.frame_current = 6
half_circle.set_point(0, arc_now[0])
half_circle.set_point(1, arc_now[3])
half_circle.place_handle(0, 0, "OUT", arc_now[1], keep_other=True)
half_circle.place_handle(0, 1, "IN", arc_now[2], keep_other=True)
got = evaluated(fanned_art)
assert worst(got, fanned_want) < 2e-5, ("turned by its own band's chord", worst(got, fanned_want))

# --- Lines drawn by their edges ------------------------------------------------------------------------------------
doc.frame_current = 0
arc = shape_layer("Arc", LINE, False)
WIDTH = 0.02
band = new_layer("Band")
ops.draw.preset_load(name="Ink")
band.add_curve([(-0.4, 0.0), (0.0, 0.0), (0.4, 0.0)], fill=False)
band.set_shape_style(0, line_width=WIDTH, line=(0.0, 0.0, 0.0, 1.0))
assert ops.object.modifier_add(type="CURVE_DEFORM") == {'FINISHED'}
band.modifier_set(0, layer=arc.name, shape=arc.shapes[0][0], precision=0.0, curve_method="ENVELOPE")
doc.frame_current = 6
# The line bent up into a smooth arc, its middle point raised.
arc.set_point(1, (0.0, 0.2))
arc.place_handle(0, 0, "OUT", (-0.4, 0.1), keep_other=True)
arc.place_handle(0, 1, "IN", (-0.2, 0.2), keep_other=True)
arc.place_handle(0, 1, "OUT", (0.2, 0.2), keep_other=True)
arc.place_handle(0, 2, "IN", (0.4, 0.1), keep_other=True)
rings = band.evaluated_line_edges(0, render=True)
assert rings, "the line is drawn by its edges"
middle, _ = band.evaluated_outline(0, steps=64)
assert max(p[1] for p in middle) > 0.1, "it is bent"
ends = (middle[0], middle[-1])
halves = []
for ring_points in rings:
    for q in ring_points:
        if min(math.dist(q, e) for e in ends) < 3 * WIDTH:
            continue
        halves.append(min(math.dist(q, m) for m in middle))
assert halves and finite([(h, h) for h in halves])
assert 0.85 * WIDTH / 2 < min(halves) and max(halves) < 1.15 * WIDTH / 2, ("about as wide as the line", min(halves),
                                                                          max(halves), WIDTH / 2)

# --- A large drawing ---------------------------------------------------------------------------------------------
doc.frame_current = 0
big_points = [(0.28 * math.cos(a) * (1 + 0.1 * math.sin(7 * a)), 0.28 * math.sin(a))
              for a in (math.tau * k / 5000 for k in range(5000))]
big = bent_by(cage, "Big", big_points)


def frame_time(**settings):
    big.modifier_set(0, **settings)
    doc.frame_current = 20
    big.evaluated()
    start = time.perf_counter()
    for k in range(3):
        cage.set_point(0, (-0.3 - 0.01 * k, -0.3))
        big.evaluated()
    return (time.perf_counter() - start) / 3


# Speed is checked only where it means something: the provers (prove_fast.py) run this on an unoptimized file and
# under a CPU cap, and set OANIM_NO_TIMING.
TIMED = "OANIM_NO_TIMING" not in os.environ
mean_value = frame_time(cage_method="MEAN_VALUE")
for method in METHODS:
    took = frame_time(cage_method="ENVELOPE", envelope_method=method)
    print("5000 points, %s: %.1f ms a frame (Mean Value %.1f ms)" % (method, took * 1000, mean_value * 1000))
    assert not TIMED or took < 6 * mean_value + 0.05, (method, took, mean_value)
# Drawn by its edges (32 places a segment, each bent): still well under a second.
big.set_shape_style(0, line_width=0.01)
for method in METHODS:
    took = frame_time(cage_method="ENVELOPE", envelope_method=method)
    print("5000 points by their edges, %s: %.1f ms a frame" % (method, took * 1000))
    assert not TIMED or took < 1.5, (method, took)

print("test_envelope_methods: OK")
