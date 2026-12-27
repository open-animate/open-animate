"""The brush settings' newer inputs. Direction: which way the line goes, up to down. Line Random: one amount for the
whole line, another for the next. Distance: how far along the line, over a length in brush widths, once, over and over or
back and forth. Each reads through its curve and range as Pressure does, on raster and vector lines, and none of them
changes the stamps' own random numbers.

Run with:  OpenAnimate --background --python tests/test_brush_inputs.py
"""

import json
import os
import tempfile

import oanim
from oanim import _oanim

wm, ops, layers = oanim.wm, oanim.ops, oanim.data.layers


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def stamps(points, inputs, what="size", raster=True, low=0.1, **settings):
    """The line's stamps, drawn with `what` following `inputs` from `low` to 1: (size, x, y, turn) each."""
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    if raster:
        assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_reset(name="Ink")
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    layer = layers.active
    ps = layer.raster_info["pixel_size"] if raster else 2.0 / 1080.0
    dynamics = {what: {name: {"on": True, "min": low, "max": 1.0} for name in inputs}}
    for k, v in {"dynamics": json.dumps(dynamics), "taperOn": 0, "fadeOn": 0, "spacing": 0.2, **settings}.items():
        tool(k, v)
    wm.set_draw(line_width=20.0 * ps)
    rows = ["%r,%r,1.0,%r" % (x * ps, y * ps, 0.01 * i) for i, (x, y) in enumerate(points)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
    if raster:
        return [(s[2], s[0], s[1], s[4]) for s in _oanim.raster_traced_stamps()[0]]
    return [(s[2], s[0], s[1], s[4]) for s in _oanim.traced_line_stamps(layer.id, 0, ps)["stamps"]]


def middle(found):
    sizes = sorted(s[0] for s in found[len(found) // 4:-(len(found) // 4)])
    return sizes[len(sizes) // 2]


up = [(0, 5 * i) for i in range(41)]
down = [(0, -5 * i) for i in range(41)]
across = [(5 * i, 0) for i in range(41)]

for raster in (True, False):
    full = middle(stamps(across, [], raster=raster))
    # Direction: thin going up, whole going down, half way across.
    assert middle(stamps(up, ["direction"], raster=raster)) < 0.15 * full
    assert abs(middle(stamps(down, ["direction"], raster=raster)) - full) < 0.02 * full
    assert abs(middle(stamps(across, ["direction"], raster=raster)) - 0.55 * full) < 0.05 * full

    # Distance: from a tenth at the start to whole at its length, and whole after it.
    once = stamps(across, ["distance"], raster=raster, distanceLength=5)
    unit = 200.0 / (once[-1][1] - once[0][1])
    at = lambda found, x: min(found, key=lambda s: abs((s[1] - found[0][1]) * unit - x))[0]
    end = max(s[0] for s in once)
    assert abs(end - full) < 0.02 * full
    assert abs(at(once, 50) - 0.55 * full) < 0.06 * full, (at(once, 50), full)
    assert abs(at(once, 150) - full) < 0.02 * full
    again = stamps(across, ["distance"], raster=raster, distanceLength=5, distanceMode=1)
    assert abs(at(again, 150) - 0.55 * full) < 0.06 * full
    back = stamps(across, ["distance"], raster=raster, distanceLength=5, distanceMode=2)
    assert abs(at(back, 150) - 0.55 * full) < 0.06 * full and at(back, 190) < 0.25 * full
    assert at(again, 190) > 0.8 * full

    # Line Random: the same all along a line.
    one = stamps(across, ["line"], raster=raster)
    inside = [s[0] for s in one[2:-2]]
    assert max(inside) - min(inside) < 0.01 * full, (min(inside), max(inside))

# Another line, another amount; Size and Thickness each their own.
ops.wm.read_homefile(confirmed="1")
assert ops.layer.new_raster() == {"FINISHED"}
ops.draw.preset_reset(name="Ink")
ops.draw.preset_load(name="Ink")
ps = layers.active.raster_info["pixel_size"]
on = {"on": True, "min": 0.0, "max": 1.0}
tool("stabilizeWindow", 0)
tool("dynamics", json.dumps({"size": {"line": on}}))
tool("taperOn", 0)
wm.set_draw(line_width=20.0 * ps)
sizes = []
for k in range(12):
    rows = ["%r,%r,1.0,%r" % (x * ps, (y + 30 * k) * ps, 0.01 * i) for i, (x, y) in enumerate(across)]
    ops.draw.stroke(samples=";".join(rows), pixel=ps)
    found = _oanim.raster_traced_stamps()[0]
    sizes.append(found[len(found) // 2][2] if found else 0.0)
assert len({round(s, 3) for s in sizes}) > 8 and max(sizes) > 2.0 * min(sizes), sizes

# The stamps' own random turns are those they had without it.
plain = stamps(across, [], what="flow", jitter=3.0)
line = stamps(across, ["line"], what="flow", jitter=3.0)
assert [round(s[3], 5) for s in plain] == [round(s[3], 5) for s in line]

# Saved with the brush: the line's stamps are the same when its file is opened again.
before = stamps(across, ["distance", "line", "direction"], raster=False, low=0.4, distanceLength=3, distanceMode=2)
sizes = [round(s[0], 4) for s in before]
assert max(sizes) > 1.5 * min(sizes) and any(a > b for a, b in zip(sizes, sizes[1:])), sizes
with tempfile.TemporaryDirectory() as folder:
    path = os.path.join(folder, "inputs.oanim")
    assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
    ops.wm.read_homefile(confirmed="1")
    assert ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
    layer = next(l for l in layers if len(l.points))
    after = [round(s[2], 4) for s in _oanim.traced_line_stamps(layer.id, 0, 2.0 / 1080.0)["stamps"]]
assert after == sizes, (sizes[:8], after[:8])

print("brush_inputs: ok")
