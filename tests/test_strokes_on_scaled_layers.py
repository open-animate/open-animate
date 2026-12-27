"""Erasers, the Fill Pen and Raster Sculpt work as wide as the view shows the brush: right out to the tip of a turn, and
on layers stretched or mirrored.

Run with:  OpenAnimate --background --python tests/test_strokes_on_scaled_layers.py
"""
import math

import _oanim
import oanim

doc, L, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
OK, NO = {"FINISHED"}, {"CANCELLED"}
PIXEL = 2.0 / doc.height


def stroke(places, **more):
    return ops.draw.stroke(samples=";".join("%r,%r,1.0,%r" % (x, y, 0.008 * i) for i, (x, y) in enumerate(places)),
                           pixel=PIXEL, **more)


def there_and_back(tip):
    out = [i * 0.01 for i in range(int(round(tip / 0.01)))] + [tip]
    return [(x, 0.0) for x in out + [tip - i * 0.01 for i in range(1, 40)]]


def eraser(size, **more):
    ops.draw.preset_load(name="Stroke Eraser")
    ops.draw.preset_reset(name="Stroke Eraser")
    wm.set_draw(fill_size=size, use_pressure=False, stabilization=0.0, **more)


# --- A Fill Pen stroke that doubles back is painted out to the turn, as far as the Stroke Pen's line goes there (its path
# rounds so sharp a turn by about half the way between two samples)
for tip in (0.40, 0.41, 0.42, 0.43, 0.435):
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new()
    ops.wm.tool_draw(mode="FILL_PEN")
    wm.set_draw(use_pressure=False, stabilization=0.0, fill_size=0.4, fill_color=(1.0, 0, 0, 1.0))
    stroke(there_and_back(tip))
    filled = L.active
    ops.layer.new()
    ops.wm.tool_draw(mode="FREEHAND")
    wm.set_draw(stabilize_window=0)
    stroke(there_and_back(tip))
    turn = max(p[0] for p in L.active.points)
    assert tip - 0.0055 < turn <= tip + 1e-6, (tip, turn)
    x = 0.0
    while filled.shape_contains(0, (x, 0.0001)):
        x += PIXEL / 4
    assert abs(x - (turn + 0.2)) < PIXEL * 1.5, (tip, x, "short by", (turn + 0.2 - x) / PIXEL)

# --- The Stroke Eraser cuts a line only the tip of its turn touches
ops.wm.read_homefile(confirmed="1")
ops.layer.new()
layer = L.active
layer.add_curve([(0.57, -0.6 + 0.06 * i) for i in range(21)], fill=False)
layer.set_shape_style(0, line_width=0.002, line=(0, 0, 0, 1.0))
eraser(0.4)
assert stroke(there_and_back(0.4)) == OK
assert layer.curve_count == 2, layer.curve_count


# --- On another picked drawing stretched one way it cuts as wide as on the active one
def gap(sx, sy, turn, across, ends):
    """How wide it cuts a line along x (or y, `across`) on a layer stretched by sx, sy and turned."""
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new()
    first = L.active
    ops.layer.new()
    other = L.active
    other.scale_x, other.scale_y, other.rotation = sx, sy, math.degrees(turn)
    co, si = math.cos(turn), math.sin(turn)

    def local(p):
        return ((p[0] * co + p[1] * si) / sx, (-p[0] * si + p[1] * co) / sy)

    def world(p):
        x, y = p[0] * sx, p[1] * sy
        return (x * co - y * si, x * si + y * co)
    line = [(-0.8 + 0.08 * i, 0.0) for i in range(21)]
    other.add_curve([local((y, x) if across else (x, y)) for x, y in line], fill=False)
    other.set_shape_style(0, line_width=0.002, line=(0, 0, 0, 1.0))
    eraser(0.1, erase_ends=ends)
    L.active = first
    first.select = other.select = True
    cross = [(0.0, -0.3 + 0.015 * i) for i in range(41)]
    assert stroke([(y, x) for x, y in cross] if across else cross) == OK
    along = [world(p)[1 if across else 0] for p in other.points]
    return min(v for v in along if v > 0) - max(v for v in along if v < 0)


for ends in ("ROUND", "ERASER_EDGE"):
    plain = gap(1, 1, 0.0, False, ends)
    assert 0.09 < plain < 0.11, (ends, plain)
    for sx, sy, turn in ((4, 1, 0.0), (1, 4, 0.0), (-3, 1, 0.0), (2, 2, 0.5), (3, 1, 0.7)):
        for across in (False, True):
            got = gap(sx, sy, turn, across, ends)
            assert abs(got - plain) < 0.006, (ends, sx, sy, turn, across, got, plain)


# --- Raster Sculpt's Twirl turns the way it says on a mirrored layer
def turned(sx, other_way="0"):
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new_raster()
    layer = L.active
    _oanim.layer_raster_fill(layer.id, -60, -6, 60, 6, 1.0, 0.0, 0.0, 1.0)
    layer.scale_x = sx
    ops.raster.warp_stroke(brush="TWIRL", points="0 0", radius=str(100 * PIXEL), pressure="1", rate="1", ticks="5",
                           falloff="CONSTANT", pin="0", other_way=other_way)
    x_sum = y_sum = 0.0
    for x in range(1, 60):
        for y in range(-60, 60):
            a = layer.raster_pixel((x + 0.5) * PIXEL / sx, (y + 0.5) * PIXEL)[3]
            x_sum += a * x
            y_sum += a * y
    return math.degrees(math.atan2(y_sum, x_sum))


plain, mirrored = turned(1.0), turned(-1.0)
assert plain < -20 and abs(mirrored - plain) < 3, (plain, mirrored)
assert turned(-1.0, "1") > 20, "and the other way"


# --- Its brushes reach as far as their circle on a stretched layer
def pushed(sx, sy, up):
    """How far an upright edge `up` of the document's pixels above the brush's middle goes, pushed 40 right."""
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new_raster()
    layer = L.active
    _oanim.layer_raster_fill(layer.id, -600, -500, 0, 500, 1.0, 0.0, 0.0, 1.0)
    layer.scale_x, layer.scale_y = sx, sy
    ops.raster.warp_stroke(brush="PUSH", points="0 0 %r 0" % (40 * PIXEL), radius=str(100 * PIXEL), pressure="1",
                           falloff="CONSTANT", pin="0")
    n = 0
    while n < 200 and layer.raster_pixel((n + 0.5) * PIXEL / sx, up * PIXEL / sy)[3] > 0.5:
        n += 1
    return n


for sx, sy in ((1, 1), (1, 4), (4, 1), (0.5, 1)):
    got = [pushed(sx, sy, up) for up in (0, 60, 120, 300)]
    assert got[2:] == [0, 0] and all(abs(v - 40) <= 4 for v in got[:2]), (sx, sy, got)

print("ok")
