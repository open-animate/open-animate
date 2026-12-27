"""The line being drawn in Solid (SceneRenderer::set_paint_light): one painted on the CPU (a water edge, brush layers)
keeps them, but is painted at Auto's detail where its brush asks for all of it, so a large one keeps up with the pen. A
small line, which Auto paints at the canvas's detail, looks as in Rendered to the last level; a large one is close to it,
its water edge still there; a brush set to Half or Quarter stays so. In Rendered nothing changes.

Run with (its pixels need a window):  OpenAnimate --python tests/test_solid_live_detail.py
"""

import math

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
W, H = 480, 270


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def live(mode, width_px, **extra):
    """The line as a viewport shows it before the pen lifts: its alphas, a row at a time."""
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    assert ops.layer.new() == {"FINISHED"}
    wm.set_shading("mode", mode)
    ops.draw.preset_load(name="Ink")
    ps = 2.0 / doc.height
    wm.set_draw(line_width=width_px * ps, line_color=(0.0, 0.2, 1.0, 1.0), weld=False, fill=False, trim=False)
    settings = {"dynamics": "{}", "spacing": 0.01, "falloff": 0, "antiAliasPx": 1.5, "flow": 0.6, "jitter": 0.0,
                "roundness": 1.0, "rendering": 2, "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0,
                "stabilizeWindow": 0, "rasterMode": 0, "dual": "null", "waterEdge": 1, "waterEdgeSize": 0.2,
                "waterEdgeOpacity": 0.8, "waterEdgeDarkness": 0.5, "paintDetail": 0, "grain": 1,
                "grainName": "Charcoal", "grainScale": 0.2, "grainDepth": 0.4, "grainEachStamp": 1, "grainMode": 1}
    settings.update(extra)
    for k, v in settings.items():
        tool(k, v)
    s = [((-120.0 + 6.0 * i) * ps, 30.0 * math.sin(i / 6.0) * ps, 0.5, 0.01 * i) for i in range(41)]
    got = _oanim.draw_live_view(s, ps, W, H, 1.0 / ps, 0.0, 0.0)
    return got and got[0]


def apart(a, b):
    d = [abs(x - y) for x, y in zip(a, b)]
    return max(d), sum(d) / len(d)


if live("RENDERED", 8.0) is None:
    print("no window: only that it runs")
else:
    small = apart(live("RENDERED", 8.0), live("SOLID", 8.0))
    assert small[0] == 0, ("a small line is not as in Rendered", small)
    full, light = live("RENDERED", 170.0), live("SOLID", 170.0)
    large = apart(full, light)
    assert large[0] > 0, "a large line is painted at the canvas's detail in Solid"
    auto, half = live("RENDERED", 170.0, paintDetail=1), live("SOLID", 170.0, paintDetail=2)
    assert apart(light, auto)[0] == 0, ("not Auto's", apart(light, auto))
    assert apart(half, live("RENDERED", 170.0, paintDetail=2))[0] == 0, "a brush set to Half is not painted so"
    plain = live("RENDERED", 170.0, waterEdge=0)
    assert large[1] * 2 < apart(full, plain)[1], ("nearer to no water edge", large, apart(full, plain))
    print("small the same; large %s from Rendered's, no water edge would be %s" % (large, apart(full, plain)))
