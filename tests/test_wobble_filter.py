"""The brush's Wobble Filter (data/wobble_filter.hh): a hand's tremble goes out of the line, a curve keeps its size, the line
ends where the pen lifted and doesn't trail it; Expression keeps larger movement; off, nothing changes. A raster stroke
painted as it goes is the one painted at once, and a mixing brush's too.

Run with:  OpenAnimate --background --python tests/test_wobble_filter.py
"""

import json
import math

import oanim

wm, ops, layers = oanim.wm, oanim.ops, oanim.data.layers
PIXEL = 2.0 / 1080.0


def fresh(raster=False, **settings):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    if raster:
        assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_reset(name="Ink")
    ops.draw.preset_load(name="Ink")
    wm.set_draw(line_width=8 * PIXEL)
    for k, v in {"dynamics": "{}", "taperOn": 0, "stabilizeWindow": 0, "stabilizeSettle": 0, "stabilizeBySpeed": 0,
                 "postCorrection": 0, "sharpenCorners": 0, **settings}.items():
        assert ops.brush.setting_set(setting=k, value=str(v), target="TOOL") == {"FINISHED"}, k
    return layers.active


def samples(points, pixel=PIXEL, step=0.005):
    return ";".join("%r,%r,1.0,%r" % (x * pixel, y * pixel, step * i) for i, (x, y) in enumerate(points))


def draw(points, **settings):
    layer = fresh(**settings)
    assert ops.draw.stroke(samples=samples(points), pixel=PIXEL) == {"FINISHED"}
    return [(p[0] / PIXEL, p[1] / PIXEL) for p in layer.points]


def shake(i, size=2.0):
    """A hand's tremble: nine times a second (200 samples each)."""
    return size * math.sin(2 * math.pi * 9 * i * 0.005)


# A shaky straight line: the tremble goes, all but near its ends; the line still ends at the pen.
shaky = [(i, shake(i)) for i in range(400)]
inner = lambda line: max(abs(y) for x, y in line if 60 < x < 340)
raw = draw(shaky)
assert inner(raw) > 1.8
steady = draw(shaky, wobbleFilter=50)
assert inner(steady) < 0.25, inner(steady)
assert inner(draw(shaky, wobbleFilter=15)) > inner(steady)
for line in (raw, steady):
    assert math.dist(line[0], shaky[0]) < 0.05 and math.dist(line[-1], shaky[-1]) < 0.05

# A curve keeps its size: a shaky circle a second and a half round.
circle = [((100 + shake(i)) * math.cos(i / 300 * 2 * math.pi), (100 + shake(i)) * math.sin(i / 300 * 2 * math.pi))
          for i in range(301)]
round_ = draw(circle, wobbleFilter=50)
radii = [math.hypot(x, y) for x, y in round_ if x < 60]
assert max(abs(r - 100) for r in radii) < 1.0, (min(radii), max(radii))

# Movement larger than a tremble was meant: Expression keeps it.
wide = [(i, 15 * math.sin(2 * math.pi * 4 * i * 0.005)) for i in range(400)]
assert inner(draw(wide, wobbleFilter=100, wobbleExpression=0)) < 5
assert inner(draw(wide, wobbleFilter=100, wobbleExpression=80)) > 13
# (The finest shake goes even then.)
fine = [(i, 15 * math.sin(2 * math.pi * 1 * i * 0.005) + (0.8 if i % 2 else -0.8)) for i in range(400)]
kept = draw(fine, wobbleFilter=80, wobbleExpression=100)
off = max(abs(y - 15 * math.sin(2 * math.pi * x * 0.005)) for x, y in kept if 60 < x < 340)
assert off < 0.4, off

# Off, Expression changes nothing.
assert draw(shaky, wobbleExpression=0) == raw

# Waits in the middle of the line, and a stroke of one or two samples.
layer = fresh(wobbleFilter=60)
rows = samples(shaky[:100]) + ";hold,0.9;" + ";".join(
    "%r,%r,1.0,%r" % (x * PIXEL, y * PIXEL, 1.0 + 0.005 * i) for i, (x, y) in enumerate(shaky[100:200]))
assert ops.draw.stroke(samples=rows, pixel=PIXEL) == {"FINISHED"}
assert all(math.isfinite(v) for p in layer.points for v in p[:2])
for few in (shaky[:1], shaky[:2]):
    fresh(wobbleFilter=60)
    assert ops.draw.stroke(samples=samples(few), pixel=PIXEL) == {"FINISHED"}

# Raster: painted as it goes, the same picture as painted at once.
for settings in ({}, {"stabilizeWindow": 30}, {"wetPaint": 1, "rasterMode": 1}):
    seen = []
    for live in ("0", "1"):
        layer = fresh(raster=True, wobbleFilter=50, **settings)
        ps = layer.raster_info["pixel_size"]
        assert ops.draw.stroke(samples=samples(shaky[:160], ps), pixel=ps, live=live) == {"FINISHED"}
        seen.append([layer.raster_pixel((x + 0.5) * ps, (y + 0.5) * ps) for x in range(-8, 170) for y in range(-8, 9)])
    assert seen[0] == seen[1], settings
    assert max(p[3] for p in seen[0]) > 0.3, settings

# The header's panel under Stabilization's arrow.
from oanim import _oanim
header = json.loads(_oanim.draw_header())
number = next(i for i in header["left"] if i["id"] == "stabilize_window")
assert [c["id"] for c in number["children"]] == ["wobble_section", "wobble_filter", "wobble_expression"]
_oanim.draw_header_apply("wobble_filter", "0")
number = next(i for i in json.loads(_oanim.draw_header())["left"] if i["id"] == "stabilize_window")
assert number["children"][2]["enabled"] is False and not number.get("lit")
_oanim.draw_header_apply("wobble_filter", "35")
number = next(i for i in json.loads(_oanim.draw_header())["left"] if i["id"] == "stabilize_window")
assert number["children"][1]["value"] == 35 and number["lit"] is True

print("wobble_filter: ok")
