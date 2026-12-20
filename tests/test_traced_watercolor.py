"""Colour mixing on raster layers (gpu/raster_traced.cc): a Traced brush's Smudge stamps take up the colour under them
(the layer as it was, seen through the line's own paint so far), carried on by the Pull, and lay it mixed with their
own paint; Blend stamps blur what is under them and mix that with their own. Each stamp mixes with what the ones before
it laid, and painting as it is drawn comes out as painting at once.

Run with:  OpenAnimate --background --python tests/test_traced_watercolor.py
"""

import math

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
Q = 1.0 / 255.0
ERASE = 28


def close(a, b, tolerance=1e-4):
    return abs(a - b) <= tolerance


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def fresh(mode=1, strength=0.4, wetness=0.7, pull=0.0, color=(0.0, 0.0, 1.0, 1.0), extra=None):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=20.0 * ps, line_color=color)
    settings = {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "antiAliasPx": 0.0, "flow": 1.0, "jitter": 0.0,
                "roundness": 1.0, "rendering": 2, "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0,
                "stabilizeWindow": 0, "rasterMode": mode, "rasterStrength": strength, "rasterWetness": wetness,
                "rasterPull": pull, "rasterBlur": 0.5, "rasterBlurFollows": 0, "rasterBlurSmooth": 0}
    settings.update(extra or {})
    for k, v in settings.items():
        tool(k, v)
    return layer, ps


def fill(layer, x0, y0, x1, y1, color):
    _oanim.layer_raster_fill(layer.id, x0, y0, x1, y1, *color)


def stroke(points, ps, live=False):
    rows = ["%r,%r,1.0,%r" % (x * ps, y * ps, 0.012 * i) for i, (x, y) in enumerate(points)]
    return ops.draw.stroke(samples=";".join(rows), pixel=ps, live="1" if live else "0")


def pixel(layer, ps, x, y):
    return layer.raster_pixel((math.floor(x) + 0.5) * ps, (math.floor(y) + 0.5) * ps)


def mixes():
    return _oanim.raster_traced_mixes()


def line(x0, x1, y):
    return [(x0, y), (x1, y)]


# --- Paint: no mixing -------------------------------------------------------------------------------------------------
layer, ps = fresh(mode=0)
fill(layer, 0, -100, 300, 100, (1.0, 0.0, 0.0, 1.0))
assert stroke(line(100.5, 200.5, 0.5), ps) == {"FINISHED"}
assert mixes() == []
assert pixel(layer, ps, 150, 0.5) == (0.0, 0.0, 1.0, 1.0)

# --- Smudge: the first stamp takes up the red under it and mixes its own blue in ------------------------------------
layer, ps = fresh(mode=1, strength=0.4, wetness=0.7)
fill(layer, 0, -100, 300, 100, (1.0, 0.0, 0.0, 1.0))
stroke(line(100.5, 200.5, 0.5), ps)
got = mixes()
r, g, b, a = got[0]
# Some of each, and over opaque paint opaque.
assert r > 0.05 and b > 0.05 and close(g, 0.0) and close(a, 1.0, 1e-3), got[0]
# Each stamp after takes up what the ones before laid too, so the line goes bluer as it goes.
assert all(q[0] <= p[0] + 1e-6 for p, q in zip(got, got[1:])), [x[0] for x in got[:10]]
assert got[-1][0] < got[0][0] - 0.1, (got[0], got[-1])
# The layer shows what was laid: the middle of the line's start as its first stamps' colour.
px = pixel(layer, ps, 100.5, 0.5)
assert px[3] > 1.0 - Q and px[2] > 0.3, px
# More Color Pickup: more of the red.
layer, ps = fresh(mode=1, strength=0.8, wetness=0.7)
fill(layer, 0, -100, 300, 100, (1.0, 0.0, 0.0, 1.0))
stroke(line(100.5, 200.5, 0.5), ps)
assert mixes()[0][0] > r + 0.02, (mixes()[0], r)

# --- Smudge on an empty layer: nothing to take up, its own blue, less of it the more it needs paint under it ---------
layer, ps = fresh(mode=1, strength=0.5, wetness=0.5)
stroke(line(100.5, 200.5, 0.5), ps)
r, g, b, a = mixes()[0]
assert close(r, 0.0) and close(g, 0.0) and close(b, 1.0, 1e-5) and 0.0 < a < 1.0, mixes()[0]
layer, ps = fresh(mode=1, strength=0.5, wetness=0.2)
stroke(line(100.5, 200.5, 0.5), ps)
assert mixes()[0][3] > a + 0.02, (mixes()[0], a)
# Wetness 1 (density 0) needs paint under it to lay any: on an empty layer it lays nothing.
layer, ps = fresh(mode=1, strength=0.5, wetness=1.0)
stroke(line(100.5, 200.5, 0.5), ps)
assert all(close(m[3], 0.0) for m in mixes())
assert pixel(layer, ps, 150, 0.5)[3] == 0.0

# --- Pull: what it took up is carried further along ---------------------------------------------------------------------
reds = {}
for pull in (0.0, 0.9):
    layer, ps = fresh(mode=1, strength=0.7, wetness=0.0, pull=pull)
    fill(layer, 0, -100, 300, 100, (1.0, 0.0, 0.0, 1.0))
    stroke(line(250.5, 450.5, 0.5), ps)
    reds[pull] = pixel(layer, ps, 380, 0.5)
assert reds[0.9][0] > reds[0.0][0] + 0.05, reds

# Pull 1 carries the first colour it took up far along, though (as the reference's Smudge rows show) it still takes up a
# little of what is under each stamp, so the red fades slowly. Pull 0 follows what is under each stamp at once: past the
# red's end the stamps lay their own blue again.
layer, ps = fresh(mode=1, strength=0.7, wetness=0.0, pull=1.0)
fill(layer, 0, -100, 300, 100, (1.0, 0.0, 0.0, 1.0))
stroke(line(250.5, 450.5, 0.5), ps)
held = mixes()
assert len(held) > 50 and held[-1][0] < held[0][0], (held[0], held[-1])
layer, ps = fresh(mode=1, strength=0.7, wetness=0.0, pull=0.0)
fill(layer, 0, -100, 300, 100, (1.0, 0.0, 0.0, 1.0))
stroke(line(250.5, 450.5, 0.5), ps)
followed = mixes()
assert followed[-1][0] < followed[0][0] - 0.2 and followed[-1][2] > followed[0][2] + 0.2, (followed[0], followed[-1])
assert held[-1][0] > followed[-1][0] + 0.2, (held[-1], followed[-1])
# Smudge's Pull goes by the stamps, not the distance along the line (the reference keeps the same share a stamp at any
# spacing): at half the spacing it carries the red half as far.
reach = {}
for spacing in (0.1, 0.05):
    layer, ps = fresh(mode=1, strength=0.7, wetness=0.0, pull=0.9, extra={"spacing": spacing})
    fill(layer, 0, -100, 300, 100, (1.0, 0.0, 0.0, 1.0))
    stroke(line(250.5, 450.5, 0.5), ps)
    reach[spacing] = pixel(layer, ps, 380, 0.5)[0]
assert reach[0.05] < reach[0.1] - 0.05 and reach[0.1] > reds[0.0][0] + 0.05, (reach, reds)

# --- Erasing takes nothing up --------------------------------------------------------------------------------------------
layer, ps = fresh(mode=1, extra={"blend": ERASE})
fill(layer, 0, -100, 300, 100, (1.0, 0.0, 0.0, 1.0))
stroke(line(100.5, 200.5, 0.5), ps)
assert mixes() == []
assert pixel(layer, ps, 150, 0.5)[3] == 0.0

# --- Blend: what is under the stamp blurred into it ------------------------------------------------------------------
# Red left of pixel 100, nothing right of it. With Color Pickup 1 (none of its own paint) and Require Paint Under 1 a
# stamp lays just the blur: its first stamp's middle 4 pixels inside the red, all red within a 2 pixel blur (0.2 of
# the line's radius 10) but some of the empty side within 6 (0.6), so the wider blur lays less there; on the red's
# edge, part red, part nothing.
for smooth in (False, True):
    held = {}
    for blur in (0.2, 0.6):
        layer, ps = fresh(mode=2, strength=1.0, wetness=1.0,
                          extra={"rasterBlur": blur, "rasterBlurSmooth": int(smooth)})
        fill(layer, 0, -100, 100, 200, (1.0, 0.0, 0.0, 1.0))
        stroke(line(96.5, 196.5, 50.5), ps)
        r, g, b, a = mixes()[0]
        assert close(r, 1.0, 1e-3) and close(g, 0.0), (smooth, blur, mixes()[0])
        held[blur] = a
    assert held[0.6] < held[0.2] - 0.02, ("further, softer", smooth, held)
edges = {}
for smooth in (False, True):
    layer, ps = fresh(mode=2, strength=1.0, wetness=1.0, extra={"rasterBlur": 0.4, "rasterBlurSmooth": int(smooth)})
    fill(layer, 0, -100, 100, 200, (1.0, 0.0, 0.0, 1.0))
    stroke(line(100.5, 200.5, 50.5), ps)
    r, g, b, a = mixes()[0]
    assert 0.05 < a < 0.95 and close(r, 1.0, 1e-3) and close(g, 0.0), (smooth, mixes()[0])
    edges[smooth] = a
assert edges[False] != edges[True], ("Smooth Blur blurs otherwise", edges)
# Its own paint by Color Pickup: some of the brush's blue, and more alpha than the blur alone where it needs less paint
# under it.
layer, ps = fresh(mode=2, strength=0.5, wetness=0.5, extra={"rasterBlur": 0.4})
fill(layer, 0, -100, 100, 200, (1.0, 0.0, 0.0, 1.0))
stroke(line(100.5, 200.5, 50.5), ps)
r, g, b, a = mixes()[0]
assert r > 0.05 and b > 0.05 and a > edges[False] + 0.02, (mixes()[0], edges)
# Following the size: each stamp blurs by a share of its own size, with Blur itself at 0, and a smaller stamp less far
# (its first stamp sits on the red's edge, so the further it blurs the nearer half the red its pick-up comes to).
def follows(width_px):
    layer, ps = fresh(mode=2, strength=1.0, wetness=1.0, extra={"rasterBlur": 0.0, "rasterBlurFollows": 1})
    wm.set_draw(line_width=width_px * ps)
    fill(layer, 0, -100, 100, 200, (1.0, 0.0, 0.0, 1.0))
    stroke(line(100.5, 200.5, 50.5), ps)
    return mixes()[0][3]


wide, narrow = follows(20.0), follows(8.0)
assert 0.05 < narrow < wide < 0.5, (wide, narrow)

# The pull carries each stamp's blur into the next where they overlap: across the edge, the blur lags behind.
alphas = {}
for pull in (0.0, 0.9):
    layer, ps = fresh(mode=2, strength=1.0, wetness=1.0, pull=pull, extra={"rasterBlur": 0.4})
    fill(layer, 0, -100, 100, 200, (1.0, 0.0, 0.0, 1.0))
    stroke(line(90.5, 130.5, 50.5), ps)
    alphas[pull] = [m[3] for m in mixes()]
assert alphas[0.0][0] == alphas[0.9][0]
assert alphas[0.9][5] > alphas[0.0][5] + 0.05, (alphas[0.0][:6], alphas[0.9][:6])

# --- Live: painting sample by sample comes out as painting at once -------------------------------------------------
path = [(10.0 + 4.0 * i, 30.0 * math.sin(i * 0.15)) for i in range(50)]
for mode, extra in ((1, {}), (2, {"rasterBlur": 0.3})):
    results = []
    for live in (False, True):
        layer, ps = fresh(mode=mode, strength=0.5, wetness=0.4, pull=0.5, extra=extra)
        fill(layer, 0, -60, 100, 60, (1.0, 0.0, 0.0, 1.0))
        fill(layer, 100, -60, 240, 0, (0.0, 0.8, 0.2, 0.7))
        stroke(path, ps, live=live)
        results.append(([pixel(layer, ps, x + 0.5, y + 0.5) for x in range(0, 220, 3) for y in range(-45, 45, 3)],
                        mixes()))
    assert results[0][1] == results[1][1], "live and at once mixed differently (%d)" % mode
    assert results[0][0] == results[1][0], "live and at once differ (%d)" % mode

print("test_traced_watercolor: all passed")
