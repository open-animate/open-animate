"""Follow Guides: a stroke goes along the document's drawing guides. A Grid's two ways, whichever the pen heads; a Perspective
guide's vanishing points, and straight up where it has one or two; a Line guide's way, on the guide itself when the stroke
starts by it; hidden guides none. Nothing is drawn until the way is picked, and a dot stays a dot.

Run with:  OpenAnimate --background --python tests/test_guide_follow.py
"""

import math

import oanim
from oanim import _oanim

wm, ops, layers = oanim.wm, oanim.ops, oanim.data.layers
doc = oanim.data.document
PIXEL = 2.0 / 1080.0


def fresh(raster=False):
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    if raster:
        assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_reset(name="Ink")
    ops.draw.preset_load(name="Ink")
    for k, v in {"dynamics": "{}", "taperOn": 0, "stabilizeWindow": 0}.items():
        ops.brush.setting_set(setting=k, value=str(v), target="TOOL")
    wm.set_draw(line_width=8 * PIXEL)
    return layers.active


def guide(kind, points):
    assert ops.guide.add(type=kind, points=" ".join("%r %r" % p for p in points)) == {"FINISHED"}


def draw(points, follow="1"):
    """The stroke's points, in the layer's space (screen pixels in)."""
    rows = ["%r,%r,1.0,%r" % (x * PIXEL, y * PIXEL, 0.01 * i) for i, (x, y) in enumerate(points)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=PIXEL, follow_guides=follow) == {"FINISHED"}
    return [(p[0] / PIXEL, p[1] / PIXEL) for p in layers.active.points]


def off_line(points, at, way):
    n = math.hypot(*way)
    return max(abs((x - at[0]) * way[1] - (y - at[1]) * way[0]) / n for x, y in points)


def wobbly(start, way, n=40):
    """Roughly along `way`, never quite."""
    w = math.hypot(*way)
    u = (way[0] / w, way[1] / w)
    return [(start[0] + 5 * i * u[0] - 6 * math.sin(i / 3) * u[1], start[1] + 5 * i * u[1] + 6 * math.sin(i / 3) * u[0])
            for i in range(n)]


# A grid, turned: along either side of its squares.
turned = (math.cos(0.3), math.sin(0.3))
for way in (turned, (-turned[1], turned[0]), (-turned[0], -turned[1])):
    fresh()
    guide("GRID", [(0.0, 0.0), (0.1 * turned[0], 0.1 * turned[1])])
    start = (37.0, -20.0)
    line = draw(wobbly(start, way))
    assert off_line(line, start, way) < 0.05, off_line(line, start, way)
    assert math.dist(line[0], start) < 0.05 and math.dist(line[-1], start) > 150

# Without it, the hand's own line; and with every guide hidden.
fresh()
guide("GRID", [(0.0, 0.0), (0.1, 0.0)])
assert off_line(draw(wobbly((0, 0), (1, 0)), follow="0"), (0, 0), (1, 0)) > 4
fresh()
guide("GRID", [(0.0, 0.0), (0.1, 0.0)])
ops.guide.settings(show="0")
assert off_line(draw(wobbly((0, 0), (1, 0))), (0, 0), (1, 0)) > 4

# Perspective: to the vanishing point it heads for (from the stroke's own start), and straight up.
left, right = (-400.0, 100.0), (500.0, 100.0)
for start, to in (((-50.0, -80.0), left), ((-50.0, -80.0), right), ((60.0, 220.0), left)):
    fresh()
    guide("PERSPECTIVE", [(p[0] * PIXEL, p[1] * PIXEL) for p in (left, right)])
    way = (to[0] - start[0], to[1] - start[1])
    assert off_line(draw(wobbly(start, way)), start, way) < 0.05
fresh()
guide("PERSPECTIVE", [(p[0] * PIXEL, p[1] * PIXEL) for p in (left, right)])
assert off_line(draw(wobbly((10, -80), (0.05, 1))), (10, -80), (0, 1)) < 0.05

# A Line guide: on it when the stroke starts by it, beside it when not.
fresh()
guide("LINE", [(-0.2, 0.0), (0.2, 0.1)])
slope, on = (0.4, 0.1), (0.0, 0.05 / PIXEL)
near = (on[0], on[1] + 8)
assert off_line(draw(wobbly(near, slope)), on, slope) < 0.05
fresh()
guide("LINE", [(-0.2, 0.0), (0.2, 0.1)])
far = (on[0], on[1] + 40)
line = draw(wobbly(far, slope))
assert off_line(line, far, slope) < 0.05 and off_line(line, on, slope) > 30

# A stroke too short to head anywhere is what was drawn.
fresh()
guide("GRID", [(0.0, 0.0), (0.1, 0.0)])
tiny = draw([(0, 0), (2, 2), (4, 4)])
assert math.dist(tiny[-1], (4, 4)) < 0.05

# A moved, turned layer: the guide stays the document's.
layer = fresh()
guide("GRID", [(0.0, 0.0), (0.1, 0.0)])
layer.rotation = math.degrees(0.5)
layer.location_x, layer.location_y = 0.1, 0.05
back = (math.cos(0.5), -math.sin(0.5))
assert off_line(draw(wobbly((0, 0), back)), (0, 0), back) < 0.05

# A raster layer's stroke, live and all at once the same.
images = []
for live in ("0", "1"):
    layer = fresh(raster=True)
    guide("GRID", [(0.0, 0.0), (0.1, 0.0)])
    ps = layer.raster_info["pixel_size"]
    rows = ["%r,%r,1.0,%r" % (x * ps, y * ps, 0.01 * i) for i, (x, y) in enumerate(wobbly((0, 0), (1, 0)))]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps, follow_guides="1", live=live) == {"FINISHED"}
    images.append([layer.raster_pixel((x + 0.5) * ps, (y + 0.5) * ps)[3] for x in range(-10, 200, 3) for y in range(-9, 9)])
    assert max(layer.raster_pixel((x + 0.5) * ps, 7.5 * ps)[3] for x in range(0, 190)) == 0.0
assert images[0] == images[1] and max(images[0]) > 0.9

# The Draw tool's switch.
wm.set_draw(follow_guides=True)
assert wm.draw_settings()["follow_guides"] is True
_oanim.draw_header_apply("follow_guides", "false")
assert wm.draw_settings()["follow_guides"] is False

print("guide_follow: ok")
