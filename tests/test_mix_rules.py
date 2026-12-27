"""How a mixing raster stroke's stamps lay their paint (gpu/raster_traced.cc: stamp_averaged, paint_mixed, MixWay,
water_edge_rim; brush_wet_mode and brush_raster_blend in data/vector.hh), held to numbers read off the reference's lone
stamps, laid 150% apart over white, a red band and clear paper.

Run with:  OpenAnimate --background --python tests/test_mix_rules.py
"""

import json
import pathlib
import struct
import tempfile
import zlib

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
RED = (220 / 255.0, 30 / 255.0, 30 / 255.0, 1.0)
WHITE = (1.0, 1.0, 1.0, 1.0)


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def stamps(color=(0.0, 0.0, 0.0, 1.0), ground=((-400, 400, WHITE),), dual=False, **extra):
    """Lone 40-pixel stamps 60 apart from x = 0 on, over `ground` (x0, x1, colour): the pixel at a place, 0-255."""
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    for x0, x1, c in ground:
        _oanim.layer_raster_fill(layer.id, x0, -100, x1, 100, *c)
    wm.set_draw(line_width=40.0 * ps, line_color=color)
    settings = {"dynamics": "{}", "spacing": 1.5, "falloff": 0, "antiAliasPx": 0.0, "flow": 1.0, "jitter": 0.0,
                "roundness": 1.0, "rendering": 2, "blend": 0, "taperOn": 0, "fadeOn": 0, "stabilizeWindow": 0,
                "wetPaint": 1, "rasterMode": 1, "rasterStrength": 0.0, "rasterWetness": 0.0, "rasterPull": 0.0,
                "rasterPressure": 0.0, "rasterBlur": 0.0, "rasterBlurFollows": 0, "rasterBlurSmooth": 0, "mixSpace": 0,
                "grain": 0, "waterEdge": 0, "dual": "null"}
    settings.update(extra)
    if dual:
        settings["dual"] = dual(ps) if callable(dual) else json.dumps({"dualMode": 1, "spacing": 1.5, "falloff": 0, "flow": 1.0, "layerScale": 1.0})
    for k, v in settings.items():
        tool(k, v)
    rows = ["%r,%r,1.0,%r" % (x * ps, 0.5 * ps, 0.004 * i) for i, x in enumerate(range(0, 241, 4))]
    # A stroke that changes nothing is cancelled.
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) in ({"FINISHED"}, {"CANCELLED"})

    def at(x, y=0):
        r, g, b, a = layer.raster_pixel((x + 0.5) * ps, (y + 0.5) * ps)
        return tuple(round(255 * v, 1) for v in (r, g, b, a))
    return at


def near(got, want, off=2.0):
    return all(abs(a - b) <= off for a, b in zip(got, want))


# --- A stamp's colour is averaged with the paint under it, by how much paint each is ----------------------------------
at = stamps()
assert near(at(60), (128, 128, 128, 255)), ("black at Paint Amount 100% lays half of itself on white", at(60))
at = stamps(ground=())
assert near(at(60), (0, 0, 0, 255)), ("and all of itself on clear paper", at(60))

# --- Carry (Paint Mode Carry, or a Smudge with a second tip) lies whole, by the stroke's blend mode --------------------
at = stamps(rasterMode=3)
assert near(at(60), (0, 0, 0, 255)), ("Carry isn't averaged", at(60))
band = ((-400, 400, RED),)
wanted = tuple(255 * RED[c] * RED[c] for c in range(3)) + (255,)
for name, how in (("Carry", dict(rasterMode=3)), ("a second tip", dict(rasterMode=1, dual=True)),
                  ("a second tip on a Blend", dict(rasterMode=2, dual=True))):
    at = stamps(color=RED, ground=band, blend=2, **how)
    assert near(at(120), wanted), (name, "multiplies", at(120), wanted)
at = stamps(color=RED, ground=band, blend=2)
assert near(at(120), tuple(255 * v for v in RED)), ("one tip's Smudge is laid Normal", at(120))

# --- The water edge goes under what the stroke mixed: none over solid paint, a rim on clear paper ----------------------
rim = dict(color=(0.2, 0.4, 0.8, 1.0), waterEdge=1, waterEdgePixels=1, waterEdgeSizePx=4.0, waterEdgeOpacity=1.0,
           waterEdgeDarkness=1.0)


def out(at):
    """The pixels from the second stamp's middle out past its edge, read before the next document takes this one's place."""
    return [at(60 + d) for d in range(0, 30)]


plain = out(stamps(color=(0.2, 0.4, 0.8, 1.0)))
edged = out(stamps(**rim))
assert all(near(a, b, 1.0) for a, b in zip(plain, edged)), ("no rim on solid paint", plain, edged)
plain = out(stamps(ground=(), flow=0.4, color=(0.2, 0.4, 0.8, 1.0)))
edged = out(stamps(ground=(), flow=0.4, **rim))
assert edged[19][3] > plain[19][3] + 60 and near(edged[0], plain[0]), ("a rim on clear paper", plain, edged)

# --- The paper holds back what a stamp takes away as well as what it lays ----------------------------------------------
# A blender carrying red onto white at Color Pickup 100%, printed through a paper and not: the paper leaves some of the
# white it would have taken, printed through each stamp or once through the whole stroke. Printing only what is laid would
# leave holes in the layer where the paper holds the paint back.
ground = ((-400, 30, RED), (30, 400, WHITE))
whole = out(stamps(ground=ground, rasterStrength=1.0, rasterPull=0.5))
for each in (1, 0):
    printed = out(stamps(ground=ground, rasterStrength=1.0, rasterPull=0.5, grain=1, grainName="Charcoal", grainDepth=1.0,
                         grainScale=0.1, grainMode=1, grainEachStamp=each))
    assert whole[5][1] < 200 and all(p[3] == 255 for p in printed), ("red carried on, the layer solid", each, whole, printed)
    assert sum(p[1] for p in printed[:20]) > sum(p[1] for p in whole[:20]) + 100, (
        "held back by the paper", each, whole, printed)

# --- A paper through the whole of a mixing stroke is printed before the line's opacity ---------------------------------
# In Subtract a line that doesn't mix has a darker paper's share taken from what its opacity left of it; a mixing one is
# printed whole, then thinned: half as strong at half the opacity, everywhere.
paper = dict(ground=(), spacing=0.1, grain=1, grainName="Charcoal", grainDepth=1.0, grainScale=0.1, grainMode=2,
             grainEachStamp=0, grainEmphasize=0)
places = [(x, y) for x in range(20, 220, 3) for y in range(-12, 13, 3)]
strengths = []
for opacity in (1.0, 0.5):  # (Each read before the next line's new file.)
    at = stamps(color=(0.0, 0.0, 0.0, opacity), **paper)
    strengths.append([at(*p)[3] for p in places])
assert sum(20 < f < 235 for f in strengths[0]) > 40, "the paper shows"
assert all(abs(h - 0.5 * f) < 2.0 for f, h in zip(*strengths)), max(abs(h - 0.5 * f) for f, h in zip(*strengths))

# --- What a brush carries thins over clear paper and keeps its colour, and takes a new one up no faster for being thin ---
# Paint Amount 0, half of what is carried kept each stamp, off red over two stamps of clear paper onto blue: the first
# stamp on blue lays the red still, the next half of each (by how much paint each is, an eighth of the red).
BLUE = (0.0, 0.0, 1.0, 1.0)
gone_on = ((-400, 30, RED), (150, 400, BLUE))
for name, mode in (("Smudge", 1), ("Carry", 3)):
    at = stamps(ground=gone_on, rasterMode=mode, rasterStrength=1.0, rasterPull=0.05)
    laid = at(120)
    assert laid[0] > 210 and laid[2] < 40, (name, "clear paper leaves the colour", laid)
    laid = at(240)
    if mode == 3:
        assert near(laid, (110, 15, 142, 255), 6.0), (name, "half of each", laid)
    else:
        assert laid[0] > 40, (name, "half of the red still in it", laid)

# Blend lays the carried colour alone however thin, until less than half a 65535th of it is left.
at = stamps(ground=((-400, 30, RED),), color=(0.0, 1.0, 0.0, 1.0), rasterMode=2, rasterStrength=1.0, rasterPull=0.01)
assert near(at(120)[:3], [255 * v for v in RED[:3]], 4.0), ("a ten thousandth of the red", at(120))
assert near(at(240)[:3], (0, 255, 0), 4.0), ("none left: the brush's own", at(240))

# --- A Light Glaze's stamps build up while Smudge or Blend mixes, and Flow by Spacing thins them; Carry's don't ----------
close = dict(ground=(), spacing=0.1, flow=0.3, color=(0.2, 0.4, 0.8, 1.0))
for mode, builds in ((1, True), (2, True), (3, False)):
    light, full = stamps(rendering=1, rasterMode=mode, **close)(100)[3], 0.3 * 255
    assert (light > full + 60) if builds else light < full + 3, (mode, "over a Light Glaze", light)
for how, thins in ((dict(rasterMode=1), True), (dict(rasterMode=3), False), (dict(rasterMode=0), False)):
    whole, thin = (stamps(ground=(), rendering=1, spacing=0.2, flow=0.5, flowBySpacing=on, **how)(-17)[3] for on in (0, 1))
    assert (thin < 0.8 * whole) if thins else abs(thin - whole) < 1.5, (how, "Flow by Spacing", whole, thin)

# --- A second tip that lays past the first is mixed as the first is, in the brush's colour ------------------------------
wide = lambda ps: json.dumps({"name": "Round (built-in)", "drawSize": 56.0 * ps, "dualMode": 5, "spacing": 1.5 / 1.4,
                              "falloff": 0, "flow": 1.0, "antiAliasPx": 0.0, "rendering": 2, "jitter": 0.0,
                              "dynamics": "{}"})
at = stamps(color=(0.0, 0.0, 1.0, 1.0), rasterMode=3, rasterStrength=0.5, rasterPull=0.5, dual=wide)
inside, past = at(120), at(120 + 24)
assert inside[0] > 60 and near(inside, past, 3.0), ("the blue mixed with the white in both", inside, past)
at = stamps(color=(0.0, 0.0, 1.0, 1.0), ground=((-400, 400, RED),), rasterMode=3, rasterStrength=1.0, rasterPull=0.5,
            dual=wide)
assert near(at(120 + 24), tuple(255 * v for v in RED), 3.0), ("red carried by both", at(120 + 24))

# --- A second tip that gives its colour too mixes that colour, its own, on a Carry line -----------------------------------
own_blue = lambda ps: json.dumps({"name": "Round (built-in)", "drawSize": 56.0 * ps, "dualMode": 0, "layerAffects": 1,
                                  "layerColorOn": True, "layerColorR": 0.0, "layerColorG": 0.0, "layerColorB": 1.0,
                                  "spacing": 1.5 / 1.4, "falloff": 0, "flow": 1.0, "antiAliasPx": 0.0, "rendering": 2,
                                  "jitter": 0.0, "dynamics": "{}"})
for strength, want in ((0.0, (0, 0, 255, 255)), (1.0, tuple(255 * v for v in RED))):
    at = stamps(color=(0.0, 1.0, 0.0, 1.0), ground=((-400, 400, RED),), rasterMode=3, rasterStrength=strength,
                rasterPull=0.5, dual=own_blue)
    assert near(at(120), want, 3.0) and near(at(120 + 24), want, 3.0), ("its own colour, mixed", strength, at(120), at(144))

# --- A picture's own colours are mixed in by Carry, and left out by Smudge and Blend, whose own paint is the line's --------
library = pathlib.Path(tempfile.mkdtemp(prefix="oanim_mix_rules_"))
(library / "Brush Shapes").mkdir()
rows = b"".join(b"\0" + b"".join(bytes((255, 0, 0, 255) if x < 32 else (0, 0, 255, 255)) for x in range(64)) for _ in range(64))
chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
(library / "Brush Shapes" / "Halves.png").write_bytes(
    b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 64, 64, 8, 6, 0, 0, 0)) +
    chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}
halves = dict(name="Halves", tipImageMode=2, tipColor=0, ground=(), color=(0.0, 1.0, 0.0, 1.0), shapeDynamics=0)
at = stamps(rasterMode=3, **halves)
assert near(at(50), (255, 0, 0, 255), 4.0) and near(at(70), (0, 0, 255, 255), 4.0), ("Carry", at(50), at(70))
# (One screened with the line's colour lays the line's alone.)
at = stamps(rasterMode=3, **dict(halves, tipColor=3))
assert near(at(50), (0, 255, 0, 255), 4.0) and near(at(70), (0, 255, 0, 255), 4.0), ("screened", at(50), at(70))
for mode in (1, 2):
    at = stamps(rasterMode=mode, **halves)
    assert near(at(50), (0, 255, 0, 255), 4.0) and near(at(70), (0, 255, 0, 255), 4.0), (mode, at(50), at(70))

print("test_mix_rules: OK")
