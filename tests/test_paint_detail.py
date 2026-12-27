"""A brush's Detail (BrushSettings::paint_detail; brush_paint_cells, CellGrid and coats_enlarged in gpu/raster_traced.cc):
Half and Quarter paint a line's stamps in cells of 2 or 4 pixels on a grid from the frame's top left corner and enlarge
them, each cell standing on the pixel half a cell in from its left and top, straight in between. Auto does so only for
lines that take much painting: by the stamp's area over the step to the next (no less than 2 pixels), times 1 for the
Round tip and up to 2 as it softens, 2 more with a paper, half with no Anti-aliasing. A paper printed through the whole
line stays at the canvas's own detail; a mixing stroke mixes with the layer in cells too.

Run with:  OpenAnimate --background --python tests/test_paint_detail.py
"""

import math

import _oanim
import oanim

wm, ops = oanim.wm, oanim.ops
FULL, AUTO, HALF, QUARTER = range(4)


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def tap(width_px, at=(0.0, 0.0), to=None, raster=True, ground=(), **extra):
    """One stamp (or a line to `to`) on a fresh layer, places in pixels from the frame's middle, y up: the layer, its pixel."""
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    if raster:
        assert ops.layer.new_raster() == {"FINISHED"}
        ops.raster.match_camera()
    else:
        assert ops.layer.new() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer, ps = oanim.data.layers.active, 2.0 / doc.height
    for x0, x1, c in ground:
        _oanim.layer_raster_fill(layer.id, x0, -100, x1, 100, *c)
    wm.set_draw(line_width=width_px * ps, line_color=(0.0, 0.0, 0.0, 1.0), weld=False, fill=False, trim=False)
    settings = {"dynamics": "{}", "spacing": 0.02, "falloff": 0, "antiAliasPx": 0.0, "flow": 1.0, "jitter": 0.0,
                "roundness": 1.0, "rendering": 2, "blend": 0, "taperOn": 0, "fadeOn": 0, "scattering": 0, "ribbon": 0,
                "stabilizeWindow": 0, "stabilizeSettle": 0, "stabilizeBySpeed": 0, "postCorrection": 0, "wetPaint": 0,
                "rasterMode": 0, "waterEdge": 0, "minWidthPx": 0.0, "edgeInside": 0, "grain": 0, "dual": "null"}
    settings.update(extra)
    for k, v in settings.items():
        tool(k, v)
    rows = ["%r,%r,1.0,%r" % (at[0] * ps, at[1] * ps, 0.0)]
    if to:
        n = int(math.dist(at, to) / 4) + 1
        rows = ["%r,%r,1.0,%r" % ((at[0] + (to[0] - at[0]) * i / n) * ps, (at[1] + (to[1] - at[1]) * i / n) * ps,
                                  0.01 * i) for i in range(n + 1)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps, live="0") == {"FINISHED"}
    return layer, ps


def row(layer, ps, y, x0, x1, channel=3):
    return [layer.raster_pixel((x + 0.5) * ps, (y + 0.5) * ps)[channel] for x in range(x0, x1)]


# A hard round stamp in cells: which cells it takes by their middles, then every pixel between the four nearest cells.
doc = oanim.data.document
LEFT, TOP = doc.width // 2, doc.height // 2
for how, f in ((HALF, 2), (QUARTER, 4)):
    at, r = (3.3, -5.7), 20.0
    layer, ps = tap(2 * r, at, paintDetail=how)

    def cell(i, j):
        """The cell i across and j down from the frame's corner: 1 where its middle is inside."""
        return 1.0 if math.dist(((i + 0.5) * f - LEFT, TOP - (j + 0.5) * f), at) < r else 0.0

    worst = 0.0
    for y in range(-30, 20, 3):
        got = row(layer, ps, y, -30, 36)
        v = (TOP - 1 - y - f / 2) / f
        for x, a in zip(range(-30, 36), got):
            u = (x + LEFT - f / 2) / f
            i, j = math.floor(u), math.floor(v)
            s, t = u - i, v - j
            want = (cell(i, j) * (1 - s) + cell(i + 1, j) * s) * (1 - t) + (cell(i, j + 1) * (1 - s) + cell(i + 1, j + 1) * s) * t
            worst = max(worst, abs(a - want))
    assert worst < 1.5 / 255, (f, worst)


def cells(width_px, **extra):
    """How many pixels wide the cells Auto paints a stamp this wide in are: the detail that gives the same edge."""
    thin = extra.get("roundness", 1.0)
    y = int(width_px * 0.3 * thin) + 1
    x = int(math.sqrt((width_px / 2) ** 2 - (y / thin) ** 2))

    def edge(how):
        layer, ps = tap(width_px, (0.3, 0.2), paintDetail=how, **extra)
        return [v for k in range(4) for v in row(layer, ps, y + k, x - 14, x + 14)]
    auto = edge(AUTO)
    same = [f for how, f in ((FULL, 1), (HALF, 2), (QUARTER, 4)) if edge(how) == auto]
    assert len(same) == 1, (width_px, extra, same)
    return same[0]


paper = {"grain": 1, "grainName": "Charcoal", "grainDepth": 0.0}
# The Round tip at 1% with Anti-aliasing: 300 pixels on, not at, the limit; with a paper three times the cost.
assert cells(300, spacing=0.01, antiAliasPx=1.5) == 1
assert cells(304, spacing=0.01, antiAliasPx=1.5) == 2
assert cells(100, spacing=0.01, antiAliasPx=1.5, **paper) == 1
assert cells(180, spacing=0.01, antiAliasPx=1.5, **paper) == 2
assert cells(330, spacing=0.01, antiAliasPx=1.5, **paper) == 2
assert cells(340, spacing=0.01, antiAliasPx=1.5, **paper) == 4
# Exactly at the limit isn't past it: the spacing counts as typed, not as the binary number nearest it.
assert cells(180, spacing=0.018, antiAliasPx=1.5, **paper) == 1
assert cells(360, spacing=0.036, antiAliasPx=1.5, **paper) == 1
# No Anti-aliasing: half the cost. Twice as far apart, half as much. A thinner tip, less.
assert cells(180, spacing=0.01, **paper) == 1
assert cells(180, spacing=0.02, antiAliasPx=1.5, **paper) == 1
assert cells(180, spacing=0.01, antiAliasPx=1.5, roundness=0.5, **paper) == 1
# Steps under 2 pixels count as 2.
assert cells(140, spacing=0.001, antiAliasPx=1.5, **paper) == 1
assert cells(150, spacing=0.001, antiAliasPx=1.5, **paper) == 2

# A paper printed through the whole line keeps its own detail (as rough from pixel to pixel in the middle of the line),
# one printed through each stamp comes out in cells.
def rough(how, each):
    layer, ps = tap(60, (-60, 0), (60, 0), paintDetail=how, spacing=1.5 if each else 0.1, grain=1, grainName="Charcoal",
                    grainDepth=1.0, grainScale=0.2, grainEachStamp=int(each))
    got = [row(layer, ps, y, -12, 12) for y in range(-10, 10)]
    return sum(abs(a - b) for r in got for a, b in zip(r, r[1:]))


assert rough(FULL, False) > 1.0
assert abs(rough(QUARTER, False) - rough(FULL, False)) < 0.02 * rough(FULL, False)
assert rough(QUARTER, True) < 0.6 * rough(FULL, True)

# A stroke that mixes takes up what is under it where it lies: a Blend over the edge of a painted area leaves the edge
# where it was, but for the half pixel enlarging moves everything by.
def blended(how):
    layer, ps = tap(40, (-40, 0.5), (40, 0.5), paintDetail=how, ground=((-90, 1, (1.0, 0.0, 0.0, 1.0)), (1, 90, (0.0, 0.0, 1.0, 1.0))),
                    wetPaint=1, rasterMode=2, rasterStrength=1.0, rasterWetness=0.0, rasterPull=0.0, rasterPressure=0.0,
                    rasterBlur=0.2, rasterBlurFollows=0, rasterBlurSmooth=1, mixSpace=0, spacing=0.2)
    return row(layer, ps, 0, -60, 60, 0)


full, half = blended(FULL), blended(HALF)
assert 0.1 < full[60] < 0.9, "it blends the edge"
assert 0.25 < sum(half) - sum(full) < 0.75, sum(half) - sum(full)

# A vector line painted in cells is painted on the CPU, as its picture; at Full it isn't. Auto goes by its own width.
for how, width, pictures in ((FULL, 40, 0), (HALF, 40, 1), (AUTO, 40, 0), (AUTO, 260, 1)):
    layer, ps = tap(width, (-100, 0), (100, 0), raster=False, paintDetail=how, spacing=0.01, antiAliasPx=1.5, **paper)
    assert len(_oanim.traced_line_pictures(layer.id)) == pictures, (how, width)

print("test_paint_detail: OK")
