"""Rules of how a line's stamps make it, held to what the reference's lone stamps and lines do (gpu/raster_traced.cc):
Light Glaze keeps the strongest stamp in its own colour (paint_stamp, paint_mixed), and a vector line of such stamps shows
the same (scene_renderer.cc's `painted`); a brush layer's own paper is printed at the line's opacity, as the base's is, and
a layer that affects colour too puts its colour in by that opacity (stroke_at); a Round tip with an input on its
Thickness is drawn as a squashed one is, at full thickness too (make_stamp).

Run with:  OpenAnimate --background --python tests/test_stamp_rules.py
"""

import json
import pathlib
import struct
import tempfile
import zlib

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
BLUE, RED = (0.0, 0.0, 1.0, 1.0), (1.0, 0.0, 0.0, 1.0)
PLAIN = {"dynamics": "{}", "spacing": 0.5, "falloff": 0, "antiAliasPx": 0.0, "flow": 1.0, "jitter": 0.0, "roundness": 1.0,
         "rendering": 2, "blend": 0, "taperOn": 0, "fadeOn": 0, "stabilizeWindow": 0, "scattering": 0, "grain": 0,
         "waterEdge": 0, "wetPaint": 0, "dual": "null", "minWidthPx": 0.0, "colorDynamics": 0, "edgeInside": 0,
         "givenSize": 1.0}


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def line(size=40.0, long=200, color=BLUE, sub=RED, raster=True, **settings):
    """A line `long` pixels to the right from x = 0: the layer, the pixel size, and the pixel at a place."""
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    assert (ops.layer.new_raster() if raster else ops.layer.new()) == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer, ps = oanim.data.layers.active, 2.0 / doc.height
    wm.set_draw(line_width=size * ps, line_color=color, sub_color=sub)
    for k, v in {**PLAIN, **settings}.items():
        tool(k, json.dumps(v(ps)) if callable(v) else v)
    rows = ["%r,%r,1.0,%r" % (x * ps, 0.5 * ps, 0.002 * x) for x in range(0, long + 1, 4)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
    return layer, ps, lambda x, y=0: layer.raster_pixel((x + 0.5) * ps, (y + 0.5) * ps)


def ink(at, x0, x1, half):
    return sum(at(x, y)[3] for x in range(x0, x1) for y in range(-half, half + 1))


def seen(pixel):
    return tuple(round(c, 2) for c in pixel[:3])


# --- Light Glaze: where stamps are as strong as each other the first one's colour stays --------------------------------
# Hard stamps 40 across and 20 apart, each its own hue at random: 5 pixels short of a stamp's middle lies in it and the
# one before, 5 past it in it and the next. With the first kept, what shows 5 past stamp i is stamp i, which without
# Light Glaze (the last on top) is what shows 5 short of it.
HUES = {"colorDynamics": 1, "hueDrift": 1.0, "colorPerLine": 0, "dynamics": json.dumps({"hue": {"random": {"min": 0.0}}})}
got = {}
for rendering in (1, 2):
    _, _, at = line(rendering=rendering, **HUES)
    got[rendering] = {(i, side): at(20 * i + 5 * side) for i in range(2, 8) for side in (-1, 1)}
    assert min(p[3] for p in got[rendering].values()) > 0.99, rendering
assert len({seen(p) for p in got[1].values()}) > 3, "the stamps differ in colour"
for i in range(2, 8):
    assert seen(got[1][i, 1]) == seen(got[2][i, -1]), ("Light Glaze keeps the first", i, got[1][i, 1], got[2][i, -1])
    assert i == 2 or seen(got[1][i, -1]) == seen(got[1][i - 1, 1]), i

# Mixing by Carry the same: a line of its own paint (no Color Pickup) keeps the first stamp's colour.
CARRY = {"wetPaint": 1, "rasterMode": 3, "rasterStrength": 0.0, "rasterWetness": 0.0, "rasterPull": 0.0,
         "rasterPressure": 0.0, "rasterBlur": 0.0}
mixed = {}
for rendering in (1, 2):
    _, _, at = line(rendering=rendering, **HUES, **CARRY)
    mixed[rendering] = {(i, side): at(20 * i + 5 * side) for i in range(2, 8) for side in (-1, 1)}
for i in range(2, 8):
    assert seen(mixed[1][i, 1]) == seen(mixed[2][i, -1]), ("Carry with Light Glaze", i, mixed[1][i, 1], mixed[2][i, -1])

# --- A brush layer's paper is printed at the line's opacity ------------------------------------------------------------
# Paper in Subtract takes its darkness from the paint. A line at half opacity has half the paint, so its layer's paper
# takes twice the share of it: all of it wherever the paper takes half or more.
PAPER = {"grain": True, "grainName": "Charcoal", "grainScale": 0.1, "grainDepth": 1.0, "grainRolling": False,
         "grainOffset": False, "grainMode": 2, "grainEachStamp": False, "grainEmphasize": False}


def layered(opacity, paper=True, affects=0, mode=1, color=BLUE):
    def tip(ps):
        t = {"name": "Round (built-in)", "drawSize": 80.0 * ps, "spacing": 0.1, "falloff": 0, "antiAliasPx": 0.0,
             "flow": 1.0, "rendering": 2, "jitter": 0.0, "dynamics": "{}", "dualMode": mode, "layerAffects": affects}
        return {**t, **(PAPER if paper else {}), **({"layerColorFrom": 1} if affects else {})}
    return line(color=color[:3] + (opacity,), sub=RED, spacing=0.1, dual=tip)[2]


places = [(x, y) for x in range(30, 170, 3) for y in range(-12, 13, 3)]
strengths = []
for opacity in (1.0, 0.5):  # (Read before the next line's new file.)
    at = layered(opacity)
    strengths.append([at(*p)[3] for p in places])
some = 0
for p, f, h in zip(places, *strengths):
    assert abs(h - max(0.5 - (1.0 - f), 0.0)) < 0.012, ("half the paint less the same paper", p, f, h)
    some += 0.02 < h < 0.48
assert some > 40, some

# A layer that affects the colour too is a paint of its own over the line's, each at the line's opacity: the two cover
# 91% at 70% and 64% at 40%, as measured on the reference.
for opacity, covers in ((1.0, 1.0), (0.7, 0.91), (0.4, 0.64)):
    at = layered(opacity, paper=False, affects=1, mode=0)
    red, _, blue, alpha = at(100)  # (premultiplied)
    assert abs(alpha - covers) < 0.01 and abs(red - opacity) < 0.02 and abs(blue - (covers - opacity)) < 0.02, (opacity, at(100))

# One that affects both by a mode that adds no paint (Lighten, 5): its colour goes in by the line's opacity.
for opacity in (1.0, 0.7, 0.4):
    red, _, blue, alpha = layered(opacity, paper=False, affects=1, mode=5)(100)
    assert abs(alpha - opacity) < 0.01 and abs(blue - opacity) < 0.02 and abs(red - opacity * opacity) < 0.02, \
        ("a lighter colour goes in by the line's opacity", opacity, (red, blue, alpha))

# --- A Round tip with an input on its Thickness is drawn as a squashed one ---------------------------------------------
# Lone stamps 14 across with an Anti-aliasing of 3.5 and Edge Inside, the thickness by a pressure that leaves it whole: 75.2
# pixels of ink where the same stamp without the input lays 89.8.
LONE = {"spacing": 3.0, "antiAliasPx": 3.5, "edgeInside": 1}
WHOLE = json.dumps({"thickness": {"pressure": {"min": 0.3}}})
at = line(size=14.0, **LONE)[2]
assert abs(ink(at, 30, 54, 10) - 89.7) < 1.0, ink(at, 30, 54, 10)
at = line(size=14.0, dynamics=WHOLE, **LONE)[2]
assert abs(ink(at, 30, 54, 10) - 75.2) < 1.0, ink(at, 30, 54, 10)

# --- With Edge Inside and no Anti-aliasing a thin Round tip is a small hard rectangle ----------------------------------
# 12 across and a quarter as thick: 10.4 pixels long (0.8 short of each end) and 2 thick (half a pixel off each side).
at = line(size=12.0, spacing=3.0, edgeInside=1, roundness=0.25)[2]
rows = {}
for x in range(24, 49):
    for y in range(-4, 5):
        if at(x, y)[3] > 0.5:
            rows.setdefault(y, []).append(x)
assert len(rows) == 2 and all(len(v) in (10, 11) and v[-1] - v[0] == len(v) - 1 for v in rows.values()), rows

# --- A spray's places are a pixel apart or more, however thin its particles --------------------------------------------
counts = {}
for thick, spacing in ((1.0, 0.05), (0.25, 0.05), (0.25, 0.15), (0.25, 0.5)):
    line(size=40.0, scattering=1, scatterMode=1, particleUnit=0, count=1, countJitter=0.0,
         particleSize=lambda ps: 6.0 * ps, roundness=thick, spacing=spacing, edgeInside=1)
    counts[thick, spacing] = len(_oanim.raster_traced_stamps()[0])
assert counts[1.0, 0.05] == counts[0.25, 0.05] == counts[0.25, 0.15], counts
assert 190 <= counts[1.0, 0.05] <= 202 and 64 <= counts[0.25, 0.5] <= 69, counts

# --- An emphasised paper on each stamp works on a soft Round tip's own strength, past full in its middle --------------
# With a paper that takes nothing at its depth of 0 but its mean, in Compare no more than its lightness shows; in
# Subtract what is left is the tip's falloff, eased and 1 / (1.3 (1 - hardness)) as strong, less the paper's mean.
# (A hardness of 0.6 is drawn 1.2 times its size.)
def soft(hardness, depth, size=60.0, **settings):
    reach = 1.5 - 0.5 * hardness
    falloff = _oanim.brush_falloff_curve(1)
    layer, ps, at = line(size=size * reach, spacing=2.0, edgeInside=1, falloff=8, falloffCurve=falloff, givenSize=1.0 / reach,
                         antiAliasPx=1.5, **{**PAPER, "grainEachStamp": True, "grainEmphasize": True, "grainDepth": depth},
                         **settings)
    stamps = _oanim.raster_traced_stamps()[0]
    x, y = stamps[1][0], stamps[1][1]
    out = {}
    for i in range(int(x - size), int(x + size)):
        for j in range(int(y - size), int(y + size)):
            t = (((i + 0.5 - x) ** 2 + (j + 0.5 - y) ** 2) ** 0.5) / (0.5 * size * reach)
            if t < 0.95:
                out.setdefault(round(t * 20), []).append((t, layer.raster_pixel((i + 0.5) * ps, (j + 0.5) * ps)[3]))
    return out


def eased(t):
    return 1.0 - 2.0 * t * t if t < 0.5 else 2.0 * (1.0 - t) ** 2


for hardness, gain in ((0.2, 1.0), (0.6, 1.0 / (1.3 * 0.4)), (0.9, 1.0 / 0.13)):
    even = [v for values in soft(hardness, 0.0).values() for v in values]
    # The mean, from where the tip is a known strength under full.
    mean = max(set(round(gain * eased(t) - a, 2) for t, a in even if 0.05 < a < 0.95),
               key=[round(gain * eased(t) - a, 2) for t, a in even if 0.05 < a < 0.95].count)
    assert 0.05 < mean < 0.95, mean
    for t, a in even:
        assert abs(a - min(max(gain * eased(t) - mean, 0.0), 1.0)) < 0.03, (hardness, t, a, mean)

# --- A vector line's Light Glaze shows the first stamp's colour too ----------------------------------------------------
# (The graphics card alone, keeping the greatest of each channel, would show a mix of both.) Background runs have no GL:
# only in a window.
W, H = 300, 80
pictures = {}
for rendering in (1, 2):
    layer, ps, _ = line(raster=False, rendering=rendering, **HUES)
    drawn = _oanim.render_kept(W, H, 1.0 / ps, 100.0 * ps, 0.0, fresh=True)
    pictures[rendering] = drawn[0] if drawn else None
if pictures[1] is None:
    print("vector Light Glaze: skipped (no GL)")
else:
    def shown(rendering, x):
        k = 4 * ((H // 2) * W + W // 2 - 100 + x)
        return tuple(pictures[rendering][k:k + 3])
    for i in range(2, 8):
        a, b = shown(1, 20 * i + 5), shown(2, 20 * i - 5)
        assert max(abs(p - q) for p, q in zip(a, b)) < 3, ("a vector line's Light Glaze keeps the first", i, a, b)

# --- A sprayed picture's places come closer the thinner it is ----------------------------------------------------------
# As far apart as its narrower side is of a pixel, half of one at least. (Last: its library stays set.)
def png_black(size):
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 0, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress((b"\0" + bytes(size)) * size)) + chunk(b"IEND", b""))


library = pathlib.Path(tempfile.mkdtemp(prefix="oanim_stamp_rules_"))
(library / "Brush Shapes").mkdir()
(library / "Brush Shapes" / "Block.png").write_bytes(png_black(16))
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}
for thick, places in ((1.0, 200), (0.6, 333), (0.3, 400)):
    line(size=40.0, name="Block", scattering=1, scatterMode=1, particleUnit=0, count=1, countJitter=0.0,
         particleSize=lambda ps: 9.0 * ps, roundness=thick, spacing=0.02, edgeInside=1)
    got = len(_oanim.raster_traced_stamps()[0])
    assert abs(got - places) <= 0.03 * places, (thick, got, places)

print("test_stamp_rules: OK")
