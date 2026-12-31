"""Curve Deform's Envelope: Even Spacing (modifier_set's even_spacing). With it, between two of the curve's points the
drawing is spread by distance along the curve:

- A handle made longer without changing the curve's shape moves nothing; without Even Spacing it slides the drawing.
- What lies half way along a stretch stays half way along it however it bends or grows, and what is at one of the
  curve's points stays with that point.
- Off the line, a point keeps its distance from it and turns with it there.
- At rest nothing moves, and a curve moved or turned as a whole takes the drawing with it exactly.
- Points a modifier of the curve's adds (a Resample, a Curve Deform of its own) are not its points: spread as without them.
- Handles of no length, a stretch fallen to a point and a Part of a closed shape all give places.
- New Curve Deforms start with it, it is saved, and a file from before it opens without it.

Run with:  OpenAnimate --background --python tests/test_envelope_even_spacing.py
"""

import json
import math
import os
import tempfile
import zipfile

import oanim

ops = oanim.ops
layers = oanim.data.layers
doc = oanim.data.document


def new_layer(name):
    ops.layer.new()
    layer = layers.active
    layer.name = name
    return layer


def worst(a, b):
    assert len(a) == len(b), (len(a), len(b))
    return max(math.dist(p, q) for p, q in zip(a, b))


def length_to(c, t, steps=4000):
    """How far along Bezier `c` it is to `t`, by many short chords."""
    def at(u):
        v = 1.0 - u
        return tuple(c[0][k] * v ** 3 + 3 * c[1][k] * v * v * u + 3 * c[2][k] * v * u * u + c[3][k] * u ** 3 for k in range(2))
    places = [at(t * i / steps) for i in range(steps + 1)]
    return sum(math.dist(a, b) for a, b in zip(places, places[1:])), places[-1]


def place_at(c, share):
    """The place `share` of the way along Bezier `c` by length."""
    whole, lo, hi = length_to(c, 1.0)[0], 0.0, 1.0
    for _ in range(30):
        mid = 0.5 * (lo + hi)
        lo, hi = (mid, hi) if length_to(c, mid, 1500)[0] < share * whole else (lo, mid)
    return length_to(c, lo, 1500)[1]


def pose(points, handles):
    for i, p in enumerate(points):
        line.place_point(i, p)
    for i, side, p in handles:
        line.place_handle(0, i, side, p, keep_other=True)


def third(a, b):
    return (a[0] + (b[0] - a[0]) / 3, a[1] + (b[1] - a[1]) / 3)


def thirds(points):
    r = []
    for i, p in enumerate(points):
        if i > 0:
            r.append((i, "IN", third(p, points[i - 1])))
        if i + 1 < len(points):
            r.append((i, "OUT", third(p, points[i + 1])))
    return r


ops.wm.read_homefile(confirmed="1")
doc.auto_key = False
doc.frame_current = 0
LINE = [(-0.4, 0.0), (0.0, 0.0), (0.4, 0.0)]
line = new_layer("Line")
line.add_curve(LINE, closed=False)
pose(LINE, thirds(LINE))

# On the line, at its points, half way and a quarter along each stretch; and off it.
ON = [(-0.4, 0.0), (-0.3, 0.0), (-0.2, 0.0), (0.0, 0.0), (0.2, 0.0), (0.4, 0.0)]
OFF = [(-0.2, 0.05), (-0.2, -0.05), (0.2, 0.08), (0.0, 0.1)]
DRAWN = ON + OFF
art = new_layer("Art")
art.add_curve(DRAWN)
art.set_shape_style(0, line_width=0.0)
assert ops.object.modifier_add(type="CURVE_DEFORM") == {'FINISHED'}
assert art.modifiers[0]["even_spacing"] is True, "a new Curve Deform starts with Even Spacing"
art.modifier_set(0, layer="Line", shape=line.shapes[0][0], precision=0.0, strength=1.0)
assert art.modifiers[0]["curve_method"] == "ENVELOPE"
SHAPE = line.shapes[0][0]


def bent(even):
    art.modifier_set(0, even_spacing=even)
    return art.evaluated()[0]


assert worst(bent(True), DRAWN) < 1e-6 and worst(bent(False), DRAWN) < 1e-6, "at rest nothing moves"

# --- A longer handle, the curve's shape the same -------------------------------------------------------------------
doc.frame_current = 6
pose(LINE, [(0, "OUT", (-0.05, 0.0))])
assert worst(bent(True), DRAWN) < 2e-6, ("a longer handle slides nothing", worst(bent(True), DRAWN))
assert worst(bent(False), DRAWN) > 0.05, ("by the handles' timing it slides", worst(bent(False), DRAWN))

# --- Bent: by distance along each stretch --------------------------------------------------------------------------
UP = [(-0.4, 0.0), (0.05, 0.3), (0.5, 0.1)]
HANDLES = [(0, "OUT", (-0.4, 0.28)), (1, "IN", (0.02, 0.3)), (1, "OUT", (0.4, 0.3)), (2, "IN", (0.5, 0.15))]
pose(UP, HANDLES)
first = [UP[0], HANDLES[0][2], HANDLES[1][2], UP[1]]
second = [UP[1], HANDLES[2][2], HANDLES[3][2], UP[2]]
want = [UP[0], place_at(first, 0.25), place_at(first, 0.5), UP[1], place_at(second, 0.5), UP[2]]
got = bent(True)
assert worst(got[:6], want) < 2e-5, ("by distance along each stretch", [math.dist(a, b) for a, b in zip(got, want)])
slid = bent(False)
assert worst(slid[:6], want) > 0.01, "not where the handles' timing puts it"
assert max(math.dist(slid[k], want[k]) for k in (0, 3, 5)) < 2e-6, "either way the curve's points hold what is at them"
# Off the line: as far from it as at rest, square to it.
for k, on, off in ((6, 2, 0.05), (7, 2, 0.05), (8, 4, 0.08)):
    a = (got[k][0] - got[on][0], got[k][1] - got[on][1])
    assert abs(math.hypot(*a) - off) < 1e-5, ("its distance kept", k, math.hypot(*a))
    c, s = (first, 0.5) if on == 2 else (second, 0.5)
    p, q = place_at(c, s - 0.002), place_at(c, s + 0.002)
    way = (q[0] - p[0], q[1] - p[1])
    assert abs(a[0] * way[0] + a[1] * way[1]) / (math.hypot(*a) * math.hypot(*way)) < 0.02, ("square to the line", k)
# Asked again (from the places kept) it is the same.
assert worst(bent(True), got) == 0.0

# --- A Resample on the curve: its new points are none of the curve's ---------------------------------------------------
layers.active = line
assert ops.object.modifier_add(type="RESAMPLE") == {'FINISHED'}
assert len(line.evaluated()[0]) > len(UP), "the Resample adds points"
fine = bent(True)
assert worst(fine[:6], want) < 2e-5, ("spread between the curve's own points", [math.dist(a, b) for a, b in zip(fine, want)])
assert worst(fine, got) < 1e-3, ("as without the Resample", worst(fine, got))
line.modifier_set(0, show=False)
assert worst(bent(True), got) == 0.0
layers.active = art

# --- Moved and turned as a whole ------------------------------------------------------------------------------------
c, s = math.cos(0.7), math.sin(0.7)
turn = lambda p: (p[0] * c - p[1] * s + 0.1, p[0] * s + p[1] * c - 0.05)
moved = [turn(p) for p in LINE]
pose(moved, thirds(moved))
assert worst(bent(True), [turn(p) for p in DRAWN]) < 2e-6, worst(bent(True), [turn(p) for p in DRAWN])

# --- Handles of no length, and a stretch fallen to a point ------------------------------------------------------------
pose(LINE, [(0, "OUT", LINE[0]), (1, "IN", LINE[1]), (1, "OUT", LINE[1]), (2, "IN", LINE[2])])
assert worst(bent(True), DRAWN) < 1e-5, ("handles of no length", worst(bent(True), DRAWN))
fallen = [(0.0, 0.0), (0.0, 0.0), (0.4, 0.0)]
pose(fallen, [(0, "OUT", (0.0, 0.0)), (1, "IN", (0.0, 0.0))] + thirds(fallen)[2:])
assert all(math.isfinite(v) for p in bent(True) for v in p), "a stretch fallen to a point"

# --- A Part of a closed shape ---------------------------------------------------------------------------------------
doc.frame_current = 0
loop = new_layer("Loop")
loop.add_curve([(-0.4, 0.0), (0.0, 0.0), (0.4, 0.0), (0.0, -0.5)], closed=True)
on_loop = new_layer("On loop")
on_loop.add_curve(ON)
assert ops.object.modifier_add(type="CURVE_DEFORM") == {'FINISHED'}
on_loop.modifier_set(0, layer="Loop", shape=loop.shapes[0][0], part=(0, 2), precision=0.0)
assert on_loop.modifiers[0]["type"] == "CURVE_DEFORM" and on_loop.modifiers[0]["curve_method"] == "ENVELOPE"
at_rest = on_loop.evaluated()[0]
assert worst(at_rest, ON) < 1e-5, worst(at_rest, ON)
doc.frame_current = 6
loop.place_point(1, (0.0, 0.2))
assert all(math.isfinite(v) for p in on_loop.evaluated()[0] for v in p) and worst(on_loop.evaluated()[0], ON) > 0.1

# --- On a curve bent by a deform of its own, whose points come and go -------------------------------------------------
doc.frame_current = 0
doc.auto_key = True
bendy = new_layer("Bendy")
bendy.add_curve([(-0.4, 0.0), (0.4, 0.0)], closed=False)
base = new_layer("Base")
base.add_curve([(-0.6, -0.2), (0.6, -0.2)], closed=False)
layers.active = bendy
assert ops.object.modifier_add(type="CURVE_DEFORM") == {'FINISHED'}
bendy.modifier_set(0, layer="Base", shape=base.shapes[0][0])
rider = new_layer("Rider")
rider.add_curve([(-0.3, 0.0), (-0.1, 0.05), (0.1, 0.0), (0.3, 0.05)])
assert ops.object.modifier_add(type="CURVE_DEFORM") == {'FINISHED'}
rider.modifier_set(0, layer="Bendy", shape=bendy.shapes[0][0], precision=0.0)
assert rider.modifiers[0]["even_spacing"] is True
doc.frame_current = 8
bendy.place_handle(0, 0, "OUT", (0.35, 0.0), keep_other=True)
base.place_point(1, (0.6, -0.2))
doc.frame_current = 48
base.place_point(1, (0.6, -0.16))
places, counts = [], set()
for frame in range(8, 49):
    doc.frame_current = frame
    places.append(rider.evaluated()[0])
    counts.add(len(bendy.evaluated()[0]))
steps = [worst(a, b) for a, b in zip(places, places[1:])]
assert len(counts) > 1, ("the bent curve's points come and go", counts)
assert max(steps) < 0.005, ("no jump as they do", max(steps), steps.index(max(steps)) + 9)
doc.auto_key = False

# --- Saved, and files from before it ----------------------------------------------------------------------------------
doc.frame_current = 0
bent(True)
folder = tempfile.mkdtemp()
path = os.path.join(folder, "even.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}
find = lambda name: next(l for l in layers.all() if l.name == name)
assert find("Art").modifiers[0]["even_spacing"] is True, "saved and opened"
find("Art").modifier_set(0, even_spacing=False)
assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}
assert find("Art").modifiers[0]["even_spacing"] is False, "off, saved and opened"


# A Cage Deform keeps it for when its shape is an open line again.
find("Art").modifier_set(0, even_spacing=True, type="CAGE_DEFORM")
assert find("Art").modifiers[0]["type"] == "CAGE_DEFORM" and find("Art").modifiers[0]["even_spacing"] is True
assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}
assert find("Art").modifiers[0]["even_spacing"] is True, "a Cage Deform's, saved and opened"
find("Art").modifier_set(0, type="CURVE_DEFORM")


def drop(node):
    if isinstance(node, dict):
        node.pop("even_spacing", None)
        for value in node.values():
            drop(value)
    elif isinstance(node, list):
        for value in node:
            drop(value)


find("Art").modifier_set(0, even_spacing=True)
assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
with zipfile.ZipFile(path) as z:
    data = json.loads(z.read("document.json"))
drop(data)
before = os.path.join(folder, "before.oanim")
with zipfile.ZipFile(before, "w") as z:
    z.writestr("document.json", json.dumps(data))
assert ops.wm.open_mainfile(filepath=before, confirmed="1") == {'FINISHED'}
assert find("Art").modifiers[0]["even_spacing"] is False, "a file from before it opens without it"

print("test_envelope_even_spacing: OK")
