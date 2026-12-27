"""Hardness is a falloff, any stamp's, as Ruwa's hardness and the proportional editing falloff shapes (brush_tip_images and
brush_falloff_at in src/assets/brushes.cc): each stamp fades from its middle (a library stamp's deepest point inside
its shape) out to its edge as the falloff says; Constant leaves it as drawn. Custom follows the brush's own curve of
Bezier points, and the preset buttons set that curve to a shape. A grainy stamp's holes are no edges: its grain stays
inside. Brushes saved with a Hardness amount open as the falloff that draws them the same. And Ink's Round tip draws
with its circle stamps.

Run with:  OpenAnimate --background --python tests/test_brush_hardness.py
"""

import json
import math
import os
import pathlib
import struct
import tempfile
import time
import zlib

import _oanim
import oanim

SIZE = 64
CONSTANT, SMOOTH, SPHERE, ROOT, INVERSE_SQUARE, SHARP, LINEAR, RANDOM, CUSTOM = range(9)
ROUND = "Round (built-in)"


def write_png(path, ink):
    """A grey PNG, black where ink(x, y) on white."""
    rows = b""
    for y in range(SIZE):
        rows += b"\0" + bytes(0 if ink(x, y) else 255 for x in range(SIZE))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", SIZE, SIZE, 8, 0, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b"")
    pathlib.Path(path).write_bytes(png)


def square(x, y):
    return 8 <= x < 56 and 8 <= y < 56


def grainy(x, y):
    return square(x, y) and not (x % 4 == 0 and y % 4 == 0)


lib = pathlib.Path(tempfile.mkdtemp(prefix="oanim_hardness_"))
assert oanim.ops.preferences.asset_library_set(directory=str(lib)) == {"FINISHED"}
write_png(lib / "Brush Shapes" / "Square.png", square)
write_png(lib / "Brush Shapes" / "Grainy.png", grainy)
assert oanim.ops.preferences.asset_library_set(directory=str(lib)) == {"FINISHED"}


def coverage(name, falloff, curve=""):
    got = _oanim.brush_tip_coverage(name, falloff, curve)
    assert got, (name, falloff, curve)
    w, h, cover = got
    return lambda x, y: cover[y * w + x]


# The old Hardness 50%: solid half the way out, then easing to the edge (brush_falloff_from_hardness).
HALF = "0,1,0,0,0.166667,0,1;0.5,1,-0.166667,0,0.166667,0,1;1,0,-0.166667,0,0,0,1"

# --- The falloff shapes, from the stamp's middle (0) to its edge (1) -------------------------------------------------
shapes = {
    CONSTANT: lambda d: 1.0,
    SMOOTH: lambda d: 3 * d * d - 2 * d ** 3,
    SPHERE: lambda d: math.sqrt(max(0.0, 2 * d - d * d)),
    ROOT: lambda d: math.sqrt(d),
    INVERSE_SQUARE: lambda d: d * (2 - d),
    SHARP: lambda d: d * d,
    LINEAR: lambda d: d,
}
for falloff, shape in shapes.items():
    for t in (0.0, 0.25, 0.5, 0.75, 1.0):
        want = shape(1.0 - t) if t < 1.0 else (1.0 if falloff == CONSTANT else 0.0)
        assert abs(_oanim.brush_falloff_at(falloff, t) - want) < 1e-4, (falloff, t)
    # Each preset button's curve is that shape: exactly, or close for the circle and the root.
    curve = _oanim.brush_falloff_curve(falloff)
    miss = max(abs(_oanim.brush_falloff_at(CUSTOM, t / 40, curve) - _oanim.brush_falloff_at(falloff, t / 40))
               for t in range(41))
    assert miss < (0.03 if falloff in (SPHERE, ROOT) else 1e-3), (falloff, miss, curve)
assert _oanim.brush_falloff_at(CUSTOM, 0.25, HALF) == 1.0 and abs(_oanim.brush_falloff_at(CUSTOM, 0.75, HALF) - 0.5) < 1e-3

# --- Constant leaves a stamp as drawn; a falloff fades it in from its edge, its middle solid ---------------------------
hard = coverage("Square", CONSTANT)
assert hard(8, 32) == 255 and hard(32, 32) == 255 and hard(7, 32) == 0
for falloff, curve in ((SMOOTH, ""), (CUSTOM, HALF), (LINEAR, ""), (SPHERE, "")):
    soft = coverage("Square", falloff, curve)
    row = [soft(x, 32) for x in range(8, 33)]  # from the edge in to the middle
    assert all(a <= b for a, b in zip(row, row[1:])), ("fades in steadily", falloff, row)
    assert row[0] < (90 if falloff == SPHERE else 40), ("faint at its edge", falloff, row)
    assert soft(32, 32) >= 250, ("solid in the middle", falloff, soft(32, 32))
    assert soft(7, 32) == 0 and soft(4, 4) == 0, "nothing outside the shape"
half, smooth, linear, sphere = (coverage("Square", f, c) for f, c in ((CUSTOM, HALF), (SMOOTH, ""), (LINEAR, ""),
                                                                      (SPHERE, "")))
# Solid deeper in than half its deepest point at the old 50%; Smooth fading all the way in.
assert half(22, 32) >= 250 and smooth(22, 32) < 230, (half(22, 32), smooth(22, 32))
assert 100 < smooth(20, 32) < 160, ("about half way in, about half", smooth(20, 32))
# Each its own shape: a sphere holds up longest, then smooth, then linear, near the edge.
assert sphere(12, 32) > smooth(12, 32) and linear(12, 32) > smooth(12, 32) * 0.9, (sphere(12, 32), smooth(12, 32),
                                                                                    linear(12, 32))
assert sphere(12, 32) > linear(12, 32), (sphere(12, 32), linear(12, 32))
assert coverage("Square", CUSTOM, HALF)(9, 32) == half(9, 32), "made once, the same again"
# A Custom curve with its edge up keeps that much of the stamp at its edge.
lifted = coverage("Square", CUSTOM, "0,1,0,0,0.333333,0,1;1,0.5,-0.333333,0,0,0,1")
assert 110 < lifted(8, 32) < 150 and lifted(32, 32) >= 250, (lifted(8, 32), lifted(32, 32))

# --- The Round tip: its circle faded by the falloff from its middle --------------------------------------------------
for falloff in (SMOOTH, LINEAR, SHARP, SPHERE):
    tip = coverage(ROUND, falloff)
    # A pixel half way out (its middle 0.508 of the radius from the centre).
    want = _oanim.brush_falloff_at(falloff, (96.5 / 128 * 2 - 1))
    assert abs(tip(96, 64) / 255 - want) < 0.02, (falloff, tip(96, 64) / 255, want)
    assert tip(64, 64) >= 245 and tip(127, 64) < 20, (falloff, tip(64, 64), tip(127, 64))
solid = coverage(ROUND, CONSTANT)
assert solid(96, 64) == 255 and solid(120, 64) == 255 and solid(0, 0) == 0
speckled = coverage(ROUND, RANDOM)
row = [speckled(x, 64) for x in range(70, 90)]
assert len(set(row)) > 10 and max(row) <= coverage(ROUND, LINEAR)(70, 64) + 2, ("speckled under Linear", row)

# --- A grainy stamp's holes are no edges: deep inside, its grain as drawn ------------------------------------------------
grain_hard, grain_soft = coverage("Grainy", CONSTANT), coverage("Grainy", CUSTOM, HALF)
assert grain_soft(32, 32) == 0 and grain_soft(33, 33) >= 250, (grain_soft(32, 32), grain_soft(33, 33))
assert grain_soft(9, 33) < 60 and grain_hard(9, 33) == 255, "its edge faded"

# --- Stamps made for a falloff nothing asks for any more are let go (a curve edited on) ------------------------------
dropped = _oanim.brush_tips_dropped()
for k in range(30):
    coverage("Square", CUSTOM, "0,1,0,0,0.333333,0,1;1,%g,-0.333333,0,0,0,1" % (k / 100))
time.sleep(2.2)
coverage("Square", CUSTOM, "0,1,0,0,0.333333,0,1;1,0.9,-0.333333,0,0,0,1")
assert _oanim.brush_tips_dropped() - dropped >= 7, ("old ones let go", _oanim.brush_tips_dropped() - dropped)
assert coverage("Square", CUSTOM, HALF)(9, 32) == half(9, 32), "made again the same"

# --- Set by script, saved and opened again -----------------------------------------------------------------------------
oanim.ops.wm.read_homefile(confirmed="1")
oanim.ops.layer.new()
layer = oanim.data.layers.active
layer.add_curve([(-1.0, 0.5), (1.0, 0.5)])
oanim.ops.mesh.select_all()
assert oanim.ops.mesh.brush_set(brush=ROUND) == {"FINISHED"}
assert layer.shape_brush(0)["falloff"] == CONSTANT and layer.shape_brush(0)["falloffCurve"] == ""
assert oanim.ops.brush.setting_set(setting="falloff", value=str(CUSTOM)) == {"FINISHED"}
assert oanim.ops.brush.setting_set(setting="falloffCurve", value=HALF) == {"FINISHED"}
for bad in ("0,1,0,0,0.1,0,1", "0.2,1,0,0,0.1,0,1;1,0,-0.1,0,0,0,1", "0,1,0,0;1,0", "0,1,0,0,0.1,0,1;nan,0,0,0,0,0,1"):
    assert oanim.ops.brush.setting_set(setting="falloffCurve", value=bad) == {"CANCELLED"}, bad
b = layer.shape_brush(0)
assert b["falloff"] == CUSTOM and b["falloffCurve"] == HALF, b["falloffCurve"]
path = os.path.join(tempfile.mkdtemp(prefix="oanim_hardness_file_"), "falloff.oanim")
assert oanim.ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
assert oanim.ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
b = oanim.data.layers.active.shape_brush(0)
assert b["falloff"] == CUSTOM and b["falloffCurve"] == HALF, ("kept in the file", b["falloff"], b["falloffCurve"])
assert oanim._oanim.layer_shape_dabs(oanim.data.layers.active.id, 0), "drawn with its stamps"

# --- Brushes saved with a Hardness amount open as the falloff that draws them the same ---------------------------------
(lib / "Brushes").mkdir(parents=True, exist_ok=True)
for name, hardness in (("Old Hard", 1.0), ("Old Soft", 0.0), ("Old Half", 0.5)):
    (lib / "Brushes" / (name + ".oabrush")).write_text(json.dumps(
        {"version": 1, "name": name, "brush": {"name": ROUND, "hardness": hardness}}))
assert oanim.ops.preferences.brushes_reload() == {"FINISHED"}
old = {p["name"]: p["brush"] for p in oanim.assets.brush_presets(True)}
assert old["Old Hard"]["falloff"] == CONSTANT and old["Old Soft"]["falloff"] == SMOOTH, (old["Old Hard"], old["Old Soft"])
assert old["Old Half"]["falloff"] == CUSTOM and old["Old Half"]["falloffCurve"] == HALF, old["Old Half"]["falloffCurve"]

# --- Ink's Round tip draws with its circle stamps ------------------------------------------------------------------------
oanim.ops.wm.read_homefile(confirmed="1")
oanim.ops.layer.new()
oanim.ops.draw.preset_load(name="Ink")
doc = oanim.data.document
pixel = 2.0 / doc.height
rows = [(-0.5 + i / 40, 0.1, 0.8, i / 80) for i in range(41)]
assert oanim.ops.draw.stroke(samples=";".join("%f,%f,%f,%f" % r for r in rows), pixel=pixel) == {"FINISHED"}
layer = oanim.data.layers.active
assert oanim._oanim.layer_shape_dabs(layer.id, 0), "Ink's line stamped with its circle"

print("brush hardness: ok")
