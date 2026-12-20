"""A vector line's blend mode on every path that draws its layer: with the Classic renderer as with GPU Geometry, and in
a layer whose mask cuts only its lines or only its fills (Cuts: Lines / Fills, as Join Lines sets up) as in one whose
mask cuts all of it, in the viewport and in File > Render.

A layer with a blended line is drawn into an image of its own and each such line laid on what is under it there
(blends_whole, draw_faded_drawing and lay_blended in scene_renderer.cc). That once needed GPU Geometry and a mask that
cut lines and fills alike, and a line drawn any other way was laid over as Normal. Either renderer draws the layer so
now, and a mask that keeps lines and fills apart is worked out in the layer's own image (draw_faded_drawing's
masks_inside). What a blended line makes is the same each way: Multiply as W3C's, Screen lighter, Erase taking the
orange line away.

The pictures need GL: background runs only build the layers. Run it in a window (a private copy, over remote control):
    OpenAnimate --python tests/test_line_blend_paths.py
"""

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
ORANGE = (0.9, 0.6, 0.1, 1.0)
BLUE = (0.1, 0.4, 0.9, 1.0)
NORMAL, MULTIPLY, SCREEN, ERASE = 0, 2, 8, 28
W, H = 400, 300


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def line(ps, color, width, blend, points):
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    wm.set_draw(line_width=width * ps, line_color=color)
    for k, v in {"dynamics": "{}", "spacing": 0.1, "flow": 1.0, "drawStartTaper": 0.0, "drawEndTaper": 0.0,
                 "drawPressure": 0, "drawOpacityPressure": 0, "rendering": 0, "mergedAlpha": 0, "grain": 0,
                 "animMiddle": 0, "waterEdge": 0, "wetPaint": 0, "rasterMode": 0, "blend": blend}.items():
        tool(k, v)
    rows = ["%r,%r,1.0,%r" % (x * ps, y * ps, 0.012 * i) for i, (x, y) in enumerate(points)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}


def crossed(blend, cuts=None):
    """An orange line across and a blue one down through it by `blend`, in a layer masked by a hidden square far from
    them whose row cuts `cuts` (no mask with None)."""
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    ps = 2.0 / doc.height
    art = oanim.data.layers.active
    art.name = "art"
    line(ps, ORANGE, 60.0, NORMAL, [(-150.0 + 5.0 * i, 0.0) for i in range(61)])
    line(ps, BLUE, 30.0, blend, [(0.0, -100.0 + 5.0 * i) for i in range(41)])
    if cuts:
        assert ops.layer.new() == {"FINISHED"}
        hole = oanim.data.layers.active
        hole.name = "hole"
        hole.add_curve([(0.5, 0.5), (0.7, 0.5), (0.7, 0.7), (0.5, 0.7)], closed=True, fill=True)
        hole.visible = False
        oanim.data.layers.active = art
        assert ops.mask.add(sources="hole", mode="SUBTRACT") == {"FINISHED"}
        assert ops.mask.set(layer=str(art.id), index="0", cuts=cuts) == {"FINISHED"}
    return ps


def at(data, x, y):
    i = ((H // 2 + y) * W + (W // 2 + x)) * 4
    return tuple(v / 255.0 for v in data[i:i + 4])


def q8(v):
    return round(v * 255.0) / 255.0


def expected(blend):
    """Where the lines cross, over the white background."""
    if blend == MULTIPLY:
        return tuple(q8(a) * q8(b) for a, b in zip(ORANGE[:3], BLUE[:3]))
    if blend == SCREEN:
        return tuple(1.0 - (1.0 - q8(a)) * (1.0 - q8(b)) for a, b in zip(ORANGE[:3], BLUE[:3]))
    return None


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    for cuts in (None, "LINES", "FILLS"):
        crossed(MULTIPLY, cuts)
    print("line blend paths: no GL, pictures not checked")
else:
    wrong = []
    for blend in (MULTIPLY, SCREEN, ERASE):
        # GPU Geometry, no mask: the path that was right all along, to hold the others to.
        ps = crossed(blend)
        wm.set_shading("gpu_geometry", True)
        right = _oanim.render_kept(W, H, 1.0 / ps, 0.0, 0.0, fresh=True)[0]
        background = at(right, 150, 120)
        if expected(blend):
            most = max(abs(a - b) for a, b in zip(at(right, 0, 0)[:3], expected(blend)))
            assert most < 0.03, ("GPU Geometry", blend, at(right, 0, 0), expected(blend))
        else:
            assert max(abs(a - b) for a, b in zip(at(right, 0, 0), background)) < 0.02, ("erased", at(right, 0, 0))
        for gpu_geometry in (True, False):
            for cuts in (None, "ALL", "LINES", "FILLS"):
                crossed(blend, cuts)
                wm.set_shading("gpu_geometry", gpu_geometry)
                got = _oanim.render_kept(W, H, 1.0 / ps, 0.0, 0.0, fresh=True)[0]
                for x, y in ((0, 0), (0, 10), (0, 60), (60, 0), (100, 0)):
                    a, b = at(got, x, y), at(right, x, y)
                    if max(abs(p - q) for p, q in zip(a, b)) >= 0.03:
                        wrong.append(("blend", blend, "GPU Geometry" if gpu_geometry else "Classic", "cuts", cuts,
                                      (x, y), [round(v, 3) for v in a], "should be", [round(v, 3) for v in b]))
                        break
    wm.set_shading("gpu_geometry", True)
    assert not wrong, "\n".join(str(w) for w in wrong)
    print("line blend paths ok")
