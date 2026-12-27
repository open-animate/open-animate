"""Edge Inside (BrushSettings::edge_inside, make_stamp in gpu/raster_traced.cc): a hard Round tip with Anti-aliasing
draws its fading edge wholly inside its size, full the Anti-aliasing's pixels in from its rim (or at its middle, where it
is narrower than that) and nothing at it, stamps under two pixels wide fading with their width, a pixel or more apart,
each laid over the last. Off, the edge is centred on the rim. A soft tip's fade is drawn inside too; a spray's particles
are drawn the same way. Squashed and soft stamps pixel by pixel: tests/test_lone_stamps.py.

Run with:  OpenAnimate --background --python tests/test_edge_inside.py
"""

import math

import _oanim
import oanim

wm, ops = oanim.wm, oanim.ops


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def rows_of(width_px, inside, aa=2.5, falloff=0, flow=1.0, spacing=0.05):
    """A straight line through the middle of pixel row 0 on a fresh raster layer: the alphas of rows -8 to 8 at x = 70."""
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=width_px * ps, line_color=(0.0, 0.0, 1.0, 1.0))
    for k, v in {"dynamics": "{}", "spacing": spacing, "falloff": falloff, "antiAliasPx": aa, "flow": flow, "jitter": 0.0,
                 "roundness": 1.0, "rendering": 2, "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0,
                 "stabilizeWindow": 0, "rasterMode": 0, "waterEdge": 0, "minWidthPx": 0.0,
                 "edgeInside": 1 if inside else 0}.items():
        tool(k, v)
    pts = [(20.0 + 2.0 * i, 0.5) for i in range(51)]
    rows = ["%r,%r,1.0,%r" % (x * ps, y * ps, 0.01 * i) for i, (x, y) in enumerate(pts)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps, live="0") == {"FINISHED"}
    return [layer.raster_pixel(70.5 * ps, (k + 0.5) * ps)[3] for k in range(-8, 9)]


def line(*args, **kw):
    """That line's ink across."""
    return sum(rows_of(*args, **kw))


def built(width_px, aa, flow, spacing):
    """The same rows worked out: stamps a pixel or more apart from x = 20, each a cone cut off at full, laid over."""
    r, step = 0.5 * width_px, max(width_px * spacing, 1.0)
    rim, thin = max(r, 1.0), min(r, 1.0)
    fade, out = min(aa, rim), []
    for k in range(-8, 9):
        bare = 1.0
        for i in range(int(100 / step) + 1):
            d = math.hypot(20.0 + i * step - 70.5, k)
            bare *= 1.0 - flow * thin * min(max((rim - d) / fade, 0.0), 1.0)
        out.append(1.0 - bare)
    return out


# Every width, flow and spacing as worked out.
for width_px, flow, spacing in ((10.0, 1.0, 0.05), (10.0, 0.3, 0.3), (5.0, 1.0, 0.3), (3.0, 0.3, 0.05), (2.0, 1.0, 0.1),
                                (1.0, 1.0, 0.1), (1.0, 0.3, 0.1)):
    got, want = rows_of(width_px, True, flow=flow, spacing=spacing), built(width_px, 2.5, flow, spacing)
    assert max(abs(g - w) for g, w in zip(got, want)) <= 0.02, ("edge inside", width_px, flow, spacing, got, want)

# Off, the line is as wide as it is set, or wider: narrower with the edge inside.
off, on = line(10.0, False), line(10.0, True)
assert off >= 9.7 and on < off - 0.8, ("centred edge", off, on)

# A soft tip's fade is inside too.
assert line(10.0, True, falloff=1) < line(10.0, False, falloff=1) - 0.05, "a soft tip's edge inside"
# No Anti-aliasing: nothing to draw inside.
assert abs(line(10.0, True, aa=0.0) - line(10.0, False, aa=0.0)) <= 1e-4, "hard edge unchanged"


def spray_stamps(inside, across):
    """A spray's particles (`across` pixels wide) on a fresh raster layer: their radii and caps."""
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=20.0 * ps, line_color=(0.0, 0.0, 0.0, 1.0))
    for k, v in {"dynamics": "{}", "spacing": 0.5, "falloff": 0, "antiAliasPx": 2.5, "flow": 1.0, "jitter": 0.0,
                 "roundness": 1.0, "rendering": 2, "blend": 0, "minWidthPx": 0.0, "stabilizeWindow": 0,
                 "scattering": 1, "scatterMode": 1, "particleUnit": 0, "particleSize": across * ps, "count": 6,
                 "edgeInside": 1 if inside else 0}.items():
        tool(k, v)
    rows = ["%r,%r,1.0,%r" % (x * ps, 0.5 * ps, 0.01 * i) for i, x in enumerate(range(0, 101, 4))]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
    got, _seed = _oanim.raster_traced_stamps()
    return [tuple(round(v, 6) for v in st[:5]) for st in got]


# A spray's particles too: each keeps its own size with its fade drawn inside it, one under two pixels wide drawn two
# across and as much fainter.
for across in (3.0, 0.5):
    on_p, off_p = spray_stamps(True, across), spray_stamps(False, across)
    assert on_p and all(abs(st[2] - max(across, 2.0) / 2.0) <= 1e-3 for st in on_p), (across, on_p[:3])
    assert [st[:4] for st in on_p] == [st[:4] for st in off_p], (across, "the same places and sizes")


def spray_ink(inside, across):
    spray_stamps(inside, across)
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    return sum(layer.raster_pixel((x + 0.5) * ps, (y + 0.5) * ps)[3] for x in range(-12, 112) for y in range(-14, 15))


on, off = spray_ink(True, 6.0), spray_ink(False, 6.0)
assert 0.0 < on < 0.8 * off, ("less paint with the edge inside", on, off)
print("edge inside: ok")
