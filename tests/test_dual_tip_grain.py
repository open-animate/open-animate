"""The dual tip's own grain and colour (the brush plan's stage 7): the second tip, a BrushSettings of its own, prints its
own grain through its coverage before that combines with the line's, and with the brush's Combine Colour (`dual_colors`)
its colour is combined into the line's by the same mode, as much as it lays at each pixel. The Traced engine (the only one) paint it so
(a Fitted line with a dual tip is painted by its stamps).

Run with:  OpenAnimate --background --python tests/test_dual_tip_grain.py
"""

import json

import oanim

wm, ops = oanim.wm, oanim.ops
NORMAL, MULTIPLY, LIGHTEN = 0, 1, 5
BLUE = (0.1, 0.4, 0.9, 1.0)
RED = (1.0, 0.0, 0.0, 1.0)


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def paint(engine, dual=None, mode=MULTIPLY, colors=False):
    """A line across a raster layer, its dual tip (extra settings over a wide, close one) combined by `mode`: its pixels
    across the middle."""
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    layer = oanim.data.layers.active
    ps = 2.0 / doc.height
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    wm.set_draw(line_width=20.0 * ps, line_color=BLUE, sub_color=RED)
    for k, v in {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "antiAliasPx": 0.0, "flow": 1.0, "jitter": 0.0,
                 "roundness": 1.0, "rendering": 0, "mergedAlpha": 0, "blend": 0, "drawStartTaper": 0.0,
                 "drawEndTaper": 0.0, "drawPressure": 0, "drawOpacityPressure": 0, "stabilizeWindow": 0,
                 "grain": 0, "dual": ""}.items():
        tool(k, v)
    if dual is not None:
        tip = {"name": "Round (built-in)", "drawSize": 40.0 * ps, "spacing": 0.1, "falloff": 0, "antiAliasPx": 0.0,
               "flow": 1.0, "rendering": 2, "jitter": 0.0, "dynamics": "{}"}
        tip.update(dual)
        # The layer's mode and what it affects are its own (Brush Layers): Both for its colour too.
        tip.update(dualMode=mode, layerAffects=1 if colors else 0)
        tool("dual", json.dumps(tip))
    rows = ["%r,%r,1.0,%r" % ((-200.0 + 5.0 * i) * ps, 0.0, 0.012 * i) for i in range(81)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
    return [layer.raster_pixel((x + 0.5) * ps, (y + 0.5) * ps) for x in range(-150, 150, 2) for y in range(-6, 7, 3)]


def alphas(pixels):
    return [p[3] for p in pixels]


def mean(xs):
    return sum(xs) / len(xs)


def straight(p):
    return tuple(c / p[3] for c in p[:3]) if p[3] > 0 else (0.0, 0.0, 0.0)


GRAIN = {"grain": True, "grainName": "Charcoal", "grainScale": 0.1, "grainDepth": 1.0, "grainRolling": False,
         "grainOffset": False, "grainMode": 1, "grainEachStamp": False}

for engine in (1,):
    # A wide, close dual tip under Multiply leaves the line as it is.
    solid = alphas(paint(engine, {}))
    assert min(solid) > 0.98, (engine, min(solid))
    # Its own grain thins the line through it: the grain shows.
    grained = alphas(paint(engine, GRAIN))
    assert 0.2 < mean(grained) < 0.95 and len({round(a, 2) for a in grained}) > 10, (engine, mean(grained))
    assert all(a <= b + 1e-3 for a, b in zip(grained, solid))
    # Its depth: none, as without it.
    assert alphas(paint(engine, dict(GRAIN, grainDepth=0.0))) == solid, engine
    # Each Stamp: through its stamps as they land, built up where they overlap, so more comes through.
    each = alphas(paint(engine, dict(GRAIN, grainEachStamp=True)))
    assert each != grained and mean(each) > mean(grained), (engine, mean(each), mean(grained))

    # --- Combine Colour: the dual tip's colour (its sub colour: red) combined into the line's by the mode ---------------
    red_tip = {"subColor": 1.0}
    assert all(max(abs(a - b) for a, b in zip(straight(p), BLUE[:3])) < 0.01
               for p in paint(engine, red_tip, MULTIPLY)), "off: the line's colour"
    want = [a * b for a, b in zip(BLUE[:3], RED[:3])]
    got = paint(engine, red_tip, MULTIPLY, colors=True)
    assert all(max(abs(a - b) for a, b in zip(straight(p), want)) < 0.01 for p in got if p[3] > 0.5), (engine, got[0])
    want = [max(a, b) for a, b in zip(BLUE[:3], RED[:3])]
    got = paint(engine, red_tip, LIGHTEN, colors=True)
    assert all(max(abs(a - b) for a, b in zip(straight(p), want)) < 0.01 for p in got if p[3] > 0.5), (engine, got[0])
    # As much as it lays: a dual tip at half flow (its stamps glazed, never past it) goes halfway.
    got = paint(engine, dict(red_tip, flow=0.5, rendering=1), LIGHTEN, colors=True)
    half = [b + (w - b) * 0.5 for b, w in zip(BLUE[:3], want)]
    middle = [p for p in got if p[3] > 0.5]
    assert middle and all(max(abs(a - b) for a, b in zip(straight(p), half)) < 0.03 for p in middle), (engine, middle[0])

print("test_dual_tip_grain: all passed")
