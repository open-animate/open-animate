"""How Raster Layers' Smudge and Blend mix what they take up with their own paint (gpu/raster_traced.cc, mix_paint and
smudge_keep): Smudge mixes its own colour in by the square of its own paint's share, Blend by the share itself however
little paint is under it, and Smudge's Stretch (Pull) keeps the same share of what it carried at each stamp, whatever
the spacing.

Run with:  OpenAnimate --background --python tests/test_wet_mix_fit.py
"""

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops


def close(a, b, tolerance=0.01):
    return abs(a - b) <= tolerance


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def fresh(mode, strength, pull=0.0, wetness=0.0, extra=None):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=20.0 * ps, line_color=(0.0, 0.0, 1.0, 1.0))
    settings = {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "antiAliasPx": 0.0, "flow": 1.0, "jitter": 0.0,
                "roundness": 1.0, "rendering": 2, "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0,
                "stabilizeWindow": 0, "wetPaint": 1, "rasterMode": mode, "rasterStrength": strength,
                "rasterWetness": wetness, "rasterPull": pull, "rasterPressure": 0.0, "rasterBlur": 0.05,
                "rasterBlurFollows": 0, "rasterBlurSmooth": 0, "mixSpace": 0}
    settings.update(extra or {})
    for k, v in settings.items():
        tool(k, v)
    return layer, ps


def fill(layer, x0, y0, x1, y1, color):
    _oanim.layer_raster_fill(layer.id, x0, y0, x1, y1, *color)


def stroke(x0, x1, ps, y=0.5):
    rows = ["%r,%r,1.0,%r" % (x * ps, y * ps, 0.012 * i) for i, x in enumerate((x0, x1))]
    # A stroke that lays just the colours already there changes nothing and is cancelled; its stamps are still kept.
    got = ops.draw.stroke(samples=";".join(rows), pixel=ps)
    assert got in ({"FINISHED"}, {"CANCELLED"}), got
    return _oanim.raster_traced_mixes()


RED = (1.0, 0.0, 0.0, 1.0)
HALF_RED = (1.0, 0.0, 0.0, 0.5)

# --- Smudge: its own blue by the square of its own paint's share (0.4 at Color Pickup 0.6) --------------------------
# Over opaque red the first stamp lays 1 - 0.4^2 = 0.84 of the red.
layer, ps = fresh(mode=1, strength=0.6)
fill(layer, 0, -100, 300, 100, RED)
r, g, b, a = stroke(100.5, 200.5, ps)[0]
assert close(r, 0.84) and close(b, 0.16) and close(a, 1.0), (r, g, b, a)
# Over red at half alpha the red's share is halved against the blue's 0.16: 0.42 / 0.58 = 0.724.
layer, ps = fresh(mode=1, strength=0.6)
fill(layer, 0, -100, 300, 100, HALF_RED)
r, g, b, a = stroke(100.5, 200.5, ps)[0]
assert close(r, 0.42 / 0.58) and close(b, 0.16 / 0.58), (r, g, b, a)

# --- Blend: its own blue by its share alone, half alpha or not -------------------------------------------------------
layer, ps = fresh(mode=2, strength=0.6)
fill(layer, 0, -100, 300, 100, HALF_RED)
r, g, b, a = stroke(100.5, 200.5, ps)[0]
assert close(r, 0.6) and close(b, 0.4), (r, g, b, a)

# --- Smudge's Pull: the share of what it carried kept at each stamp, 20 x pull / (20 x pull + 1) --------------------
# Stamps a spacing and a half apart don't overlap: the first takes up red alone, the second green alone, and at Color
# Pickup 100% each lays just what the stamps before it took up: the second the first's red whole, whatever the Pull, the
# third what is left of it.
def reds(pull, spacing):
    layer, ps = fresh(mode=1, strength=1.0, pull=pull, extra={"spacing": spacing})
    # The line is 20 wide, so the stamps are 20 x spacing apart: the colours meet halfway between them.
    edge = round(100.5 + 10 * spacing)
    fill(layer, 0, -100, edge, 100, RED)
    fill(layer, edge, -100, 400, 100, (0.0, 1.0, 0.0, 1.0))
    mixes = stroke(100.5, 100.5 + 60 * spacing, ps)
    assert len(mixes) >= 3, mixes
    return mixes[1][0], mixes[2][0]


for pull in (0.25, 0.5, 1.0):
    held = 20.0 * pull / (20.0 * pull + 1.0)
    for spacing in (1.5, 2.0):
        second, third = reds(pull, spacing)
        assert close(second, 1.0), ("a stamp lays what was taken up before it", pull, spacing, second)
        assert close(third, held), (pull, spacing, third, held)
# Pull 0 keeps none of it.
assert close(reds(0.0, 1.5)[1], 0.0)

print("wet mix fit: OK")
