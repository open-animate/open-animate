"""A line being drawn on a vector layer shows its blend mode as it goes, as the finished line will.

The viewport draws a brushed line still being drawn alone and lays it over the canvas (draw_live_brushed). With a blend
mode, that picture is the change the line makes to its layer's own shapes as shown (rendered apart once a stroke,
SceneRenderer::set_line_under, the LineBlend program's LINE_BLEND_CHANGE): a Multiply line darkens the orange line under
it while the pen is still down, not only once it lifts. A mode no picture laid over the canvas can show (Erase, Behind,
Screen and the others draw_live_on_canvas names) is drawn by the canvas itself, from a copy of the document with the line in it
(draw_live_line_shown). Either way, what the viewport shows before the pen lifts (_oanim.draw_live_view) is what it
renders once the line is drawn, and it keeps to the line's own layer: a layer under it is left alone.

The pictures need GL: background runs only check the choice of path. Run it in a window (a private copy, over remote
control):
    OpenAnimate --python tests/test_live_line_blend.py
"""

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
W, H = 600, 400
ORANGE = (0.9, 0.6, 0.1, 1.0)
GREEN = (0.2, 0.8, 0.3, 1.0)
BLUE = (0.1, 0.4, 0.9, 1.0)
NORMAL, MULTIPLY, SCREEN, DIFFERENCE, ERASE, BEHIND = 0, 2, 8, 21, 28, 29


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def brush(ps, color, blend):
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    wm.set_draw(line_width=30.0 * ps, line_color=color)
    for k, v in {"dynamics": "{}", "spacing": 0.1, "flow": 1.0, "drawStartTaper": 0.0, "drawEndTaper": 0.0,
                 "drawPressure": 0, "drawOpacityPressure": 0, "rendering": 0, "mergedAlpha": 0, "grain": 0,
                 "wetPaint": 0, "rasterMode": 0, "waterEdge": 0, "blend": blend}.items():
        tool(k, v)


def samples(points, ps):
    return [(x * ps, y * ps, 1.0, 0.012 * i) for i, (x, y) in enumerate(points)]


def stroke(points, ps):
    rows = ["%r,%r,%r,%r" % s for s in samples(points, ps)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}


def scene(blend, layer_under=False):
    """An orange line across (and a green one across lower down, in a layer below, with `layer_under`), the Draw tool
    set to draw a blue line down through both by `blend`."""
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    ps = 2.0 / doc.height
    if layer_under:
        brush(ps, GREEN, NORMAL)
        stroke([(-120.0 + 5.0 * i, 60.0) for i in range(49)], ps)
        assert ops.layer.new() == {"FINISHED"}
    brush(ps, ORANGE, NORMAL)
    stroke([(-200.0 + 5.0 * i, 0.0) for i in range(81)], ps)
    ops.wm.tool_draw()
    brush(ps, BLUE, blend)
    return ps


DOWN = [(0.0, -100.0 + 5.0 * i) for i in range(41)]
# (On the crossing, the blue line alone, where it crosses the green line in the layer below (left alone: a line's blend
# keeps to its own layer), the orange line alone, the green line alone, nothing.)
PROBES = [(0, 0), (0, 8), (0, 30), (0, 60), (60, 0), (-60, 60), (150, 150)]


def at(data, x, y):
    i = ((H // 2 + y) * W + (W // 2 + x)) * 4
    return tuple(data[i:i + 4])


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    for blend in (MULTIPLY, ERASE):
        scene(blend)
        assert _oanim.draw_live_view(samples(DOWN, 2.0 / oanim.data.document.height), 1.0, 8, 8, 1.0, 0.0, 0.0) is None
    print("live line blend: no GL, pictures not checked")
else:
    for blend in (NORMAL, MULTIPLY, SCREEN, DIFFERENCE, ERASE, BEHIND):
        for layer_under in (False, True):
            ps = scene(blend, layer_under)
            zoom = 1.0 / ps
            live, on_canvas = _oanim.draw_live_view(samples(DOWN, ps), ps, W, H, zoom, 0.0, 0.0)
            # Screen keeps the pixels' alpha (it lights only paint already there): no picture laid over shows it.
            assert on_canvas == (blend in (SCREEN, ERASE, BEHIND)), (blend, on_canvas)
            stroke(DOWN, ps)
            final = _oanim.render_kept(W, H, zoom, 0.0, 0.0, fresh=True)[0]
            for x, y in PROBES:
                a, b = at(live, x, y), at(final, x, y)
                most = max(abs(p - q) for p, q in zip(a, b))
                assert most <= 3, ("blend", blend, "layer under", layer_under, (x, y), "while drawing", a,
                                   "once drawn", b)
        print("live line blend", blend, "ok")
    print("live line blend ok")
