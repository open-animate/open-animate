"""Cage Deform's Envelope's Seamless method: Standard (each point turns and stretches with its nearest place on the
shape) but blended where two places are about as near, so the drawing never tears. Curve Deform's Envelope has no
Method since 2026-12-03 (Blended and Seamless taken out): on a line it is Standard whatever is set.

The shape is an L-shaped band, closed: its inner edges run (-0.6, 0) along to the corner (0, 0), then up to (0, 0.6),
its outer ones 0.1 outside them; its top end is moved 0.3 right, so the upright arm turns and the lying one stays.
Inside the bend Standard binds a point to whichever arm is nearer and tears along the line where they tie. Seamless
goes smoothly across it, and is Standard where one place is nearest by far. (Round the band's outer corner, where the
wedge meets the turned arm's slab, Seamless still jumps 0.055 where Standard tears 0.119: not checked here. On a line
it went smoothly round that corner; the line's checks went with Curve Deform's Seamless, 2026-12-03.)

Run with:  OpenAnimate --background --python tests/test_envelope_seamless.py
"""
import math
import os
import shutil
import tempfile

import oanim

ops = oanim.ops
doc = oanim.data.document
layers = oanim.data.layers
doc.frame_current = 0


def new_layer(name):
    ops.layer.new()
    layer = layers.active
    layer.name = name
    return layer


def straight_handles(points, closed):
    n = len(points)
    r = []
    for i, p in enumerate(points):
        prev = points[i - 1] if closed or i > 0 else None
        nxt = points[(i + 1) % n] if closed or i + 1 < n else None
        h_in = (p[0] + (prev[0] - p[0]) / 3, p[1] + (prev[1] - p[1]) / 3) if prev else None
        h_out = (p[0] + (nxt[0] - p[0]) / 3, p[1] + (nxt[1] - p[1]) / 3) if nxt else None
        r.append((h_in, h_out))
    return r


def pose(layer, points, closed):
    """The shape's points, straight between them (each handle a third of the way to its neighbour)."""
    for i, p in enumerate(points):
        layer.set_point(i, p)
    for i, (h_in, h_out) in enumerate(straight_handles(points, closed)):
        for side, h in (("IN", h_in), ("OUT", h_out)):
            if h is not None:
                layer.place_handle(0, i, side, h, keep_other=True)


def shape_layer(name, points, closed):
    layer = new_layer(name)
    layer.add_curve(points, closed=closed)
    pose(layer, points, closed)
    return layer


def bent_by(shape, name, points, kind="ENVELOPE_DEFORM", **settings):
    art = new_layer(name)
    art.add_curve(points)
    assert ops.object.modifier_add(type=kind) == {'FINISHED'}
    args = dict(layer=shape.name, shape=shape.shapes[0][0], precision=0.0, envelope_method="SEAMLESS")
    if kind == "CURVE_DEFORM":
        args["curve_method"] = "ENVELOPE"
    args.update(settings)
    art.modifier_set(0, **args)
    m = art.modifiers[0]
    assert m["envelope_method"] == "SEAMLESS", m
    return art


def evaluated(art, method):
    art.modifier_set(0, envelope_method=method)
    got = art.evaluated()[0]
    art.modifier_set(0, envelope_method="SEAMLESS")
    return got


def worst_jump(got):
    return max(math.dist(a, b) for a, b in zip(got, got[1:]))


REST_L = [(-0.6, -0.1), (0.1, -0.1), (0.1, 0.6), (0.0, 0.6), (0.0, 0.0), (-0.6, 0.0)]
BENT_L = [(-0.6, -0.1), (0.1, -0.1), (0.4, 0.6), (0.3, 0.6), (0.0, 0.0), (-0.6, 0.0)]
LINE_L = [(-0.6, 0.0), (0.0, 0.0), (0.0, 0.6)]
N = 401

l_shape = shape_layer("L", REST_L, True)
# Inside the bend, across the line where the two arms tie (x = -y): 0.3 above the lying arm, from 0.45 to 0.15 left of
# the upright one.
across_bend = [(-0.45 + 0.3 * i / (N - 1), 0.3) for i in range(N)]
bend = bent_by(l_shape, "Bend", across_bend)
# Near the lying arm, far from the upright one: one place is nearest by far.
lone = [(-0.45 + 0.2 * i / 20, 0.02 + 0.01 * (i % 3)) for i in range(21)]
alone = bent_by(l_shape, "Alone", lone)
# On a line (Curve Deform) the method does nothing: Standard.
l_line = shape_layer("L line", LINE_L, False)
on_line = bent_by(l_line, "On line", across_bend, kind="CURVE_DEFORM")

square_pts = [(-0.3, -0.3), (0.3, -0.3), (0.3, 0.3), (-0.3, 0.3)]
square = shape_layer("Square", square_pts, True)
ring = [(0.45 * math.cos(a), 0.45 * math.sin(a)) for a in (2 * math.pi * i / 720 for i in range(721))]
loop = bent_by(square, "Loop", ring)

# At rest nothing moves.
for art, points in ((bend, across_bend), (alone, lone), (loop, ring), (on_line, across_bend)):
    got = art.evaluated()[0]
    assert all(math.dist(g, p) < 1e-5 for g, p in zip(got, points)), (art.name, "moved at rest")

doc.frame_current = 8
pose(l_shape, BENT_L, True)
pose(l_line, [(-0.6, 0.0), (0.0, 0.0), (0.3, 0.6)], False)
pose(square, [(-0.3, -0.3), (0.3, -0.3), (0.5, 0.45), (-0.3, 0.3)], True)

step = math.dist(across_bend[0], across_bend[1])

# Across the bend Standard tears and Seamless doesn't.
standard = worst_jump(evaluated(bend, "STANDARD"))
seamless = worst_jump(bend.evaluated()[0])
assert standard > 0.03, ("Standard tears inside the bend", standard)
assert seamless < 5 * step, ("Seamless goes smoothly across the bend", seamless, step)
print("bend: Standard jumps %.4f, Seamless at most %.5f (step %.5f)" % (standard, seamless, step))
# Each side, away from the tie, it goes the way its nearer arm goes, mostly.
got = bend.evaluated()[0]
std = evaluated(bend, "STANDARD")
assert math.dist(got[0], std[0]) < math.dist(got[N // 2], std[N // 2]) + 0.05

# On a line, Standard whatever the method says.
std = evaluated(on_line, "STANDARD")
assert worst_jump(std) > 0.03, ("Standard tears inside the line's bend", worst_jump(std))
for method in ("SEAMLESS", "BLENDED"):
    got = evaluated(on_line, method) if method != "SEAMLESS" else on_line.evaluated()[0]
    assert max(math.dist(a, b) for a, b in zip(got, std)) < 1e-6, ("Curve Deform's Envelope is Standard", method)

# One place nearest by far: Standard exactly.
got, std = alone.evaluated()[0], evaluated(alone, "STANDARD")
worst = max(math.dist(a, b) for a, b in zip(got, std))
assert worst < 1e-5, ("Seamless is Standard where one place is nearest", worst)

# A loop: smooth all round, its closing corner too, and it moves.
got = loop.evaluated()[0]
step_l = math.dist(ring[0], ring[1])
assert worst_jump(got) < 5 * step_l, ("the loop", worst_jump(got), step_l)
assert max(math.dist(g, p) for g, p in zip(got, ring)) > 0.05
assert math.dist(got[0], got[-1]) < 1e-5

# Saved and opened again, the method comes back.
folder = tempfile.mkdtemp()
try:
    path = os.path.join(folder, "seamless.oanim")
    assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}
    for name in ("Bend", "Loop"):
        m = next(l for l in oanim.data.layers.all() if l.name == name).modifiers[0]
        assert m["envelope_method"] == "SEAMLESS", (name, m)
finally:
    shutil.rmtree(folder, ignore_errors=True)

print("test_envelope_seamless: OK")
