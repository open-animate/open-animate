"""Vector lines don't mix: a line set to Smudge or Blend (Raster Layers' modes) is laid on a vector layer as plain
paint, as the reference's vector layers lay it, while it is drawn and once finished. Drawn over another line it takes none
of its colour up (draw_live_mixing paints nothing under it, traced_line_paint mixes with nothing), and with nothing else
to paint it is plain stamps. Raster layers still mix.

Run with:  OpenAnimate --background --python tests/test_live_line_mixing.py
"""

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
Q = 1.0 / 255.0
ORANGE = (0.9, 0.6, 0.1, 1.0)
BLUE = (0.0, 0.2, 1.0, 1.0)
ALONG = [(-100.0 + 4.0 * i, 0.0) for i in range(51)]
ACROSS = [(0.0, -45.0 + 2.0 * i) for i in range(46)]
GRID = [(x, y) for x in range(-20, 21, 3) for y in range(-50, 50, 3)]
SMUDGE = {"rasterMode": 1, "rasterStrength": 0.6, "rasterWetness": 0.3, "rasterPull": 0.7}


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def brush(ps, color, engine, **extra):
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    wm.set_draw(line_width=20.0 * ps, line_color=color)
    base = {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "antiAliasPx": 1.5, "flow": 1.0, "jitter": 0.0,
            "roundness": 1.0, "rendering": 2, "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0,
            "drawPressure": 0, "drawOpacityPressure": 0, "stabilizeWindow": 0, "stabilizeSettle": 0,
            "rasterMode": 0, "waterEdge": 0, "dual": ""}
    base.update(extra)
    for k, v in base.items():
        tool(k, v)


def samples(points, ps):
    return [(x * ps, y * ps, 1.0, 0.012 * i) for i, (x, y) in enumerate(points)]


def stroke(points, ps):
    rows = ["%r,%r,%r,%r" % s for s in samples(points, ps)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}


def fresh():
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    assert ops.layer.new() == {"FINISHED"}
    return oanim.data.layers.active, 2.0 / doc.height


def pixels(index):
    return [_oanim.traced_line_picture_pixel(index, x, y) for x, y in GRID]


def straight(p):
    return [c / p[3] for c in p[:3]] if p[3] > 0.05 else [0.0, 0.0, 0.0]


def painted_over_orange(**extra):
    """A blue line with a water edge (so it is painted on the CPU) across an orange one: its picture, live and finished."""
    layer, ps = fresh()
    brush(ps, ORANGE, 1, waterEdge=1)
    stroke(ALONG, ps)
    brush(ps, BLUE, 1, waterEdge=1, **extra)
    live, mixed = _oanim.draw_live_pictures(samples(ACROSS, ps), ps)
    assert not mixed and len(live) == 1, (extra, mixed, live)
    drawn = pixels(0)
    stroke(ACROSS, ps)
    assert len(_oanim.traced_line_pictures(layer.id)) == 2
    return drawn, pixels(1)


plain_live, plain = painted_over_orange()
for name, extra in (("smudge", SMUDGE), ("blend", {"rasterMode": 2, "rasterStrength": 0.6})):
    live, finished = painted_over_orange(**extra)
    # The same picture as the plain line's, live and finished: it took up no orange.
    assert live == plain_live, (name, "live line mixed")
    assert finished == plain, (name, "finished line mixed")
    assert max(straight(p)[0] for p in finished) < 0.02, (name, "picked up orange")
    print(name, "takes nothing up")

# With no water edge or dual tip a line set to mix is plain stamps: nothing painted, live or finished.
layer, ps = fresh()
brush(ps, ORANGE, 1)
stroke(ALONG, ps)
brush(ps, BLUE, 1, **SMUDGE)
live, mixed = _oanim.draw_live_pictures(samples(ACROSS, ps), ps)
assert not mixed and live == [], live
stroke(ACROSS, ps)
assert _oanim.traced_line_pictures(layer.id) == []

print("test_live_line_mixing: all passed")
