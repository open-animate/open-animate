"""A line that runs through one of its own points more than once is one line all the same, whichever of its points that is: its
start merged onto a point further along it (a 9) as its end onto one before (a 6), both ends (an 8 from its middle), and
lines joined on to it; the brush paints it from end to end. A filled one keeps its loop and its tail apart.

Run with:  OpenAnimate --background --python tests/test_line_on_itself.py
"""

import json
import os
import shutil
import tempfile
import zipfile

import oanim
from oanim import _oanim

ops, wm, layers = oanim.ops, oanim.wm, oanim.data.layers
NINE = [(0.0, 0.0), (0.25, 0.15), (0.0, 0.35), (-0.25, 0.15), (0.0, 0.02), (0.3, -0.2), (0.1, -0.4)]
EIGHT = [(0.0, 0.0), (0.25, 0.2), (0.0, 0.4), (-0.25, 0.2), (0.0, 0.02), (0.25, -0.2), (0.0, -0.4), (-0.25, -0.2),
         (0.0, -0.02)]


def line(points, merge, fill=False):
    ops.wm.read_homefile(confirmed="1")
    layer = layers.active
    ops.wm.tool_draw(mode="FREEHAND")
    ops.draw.preset_load(name="Ink")
    wm.set_draw(line_width=0.03, line_color=(0.0, 0.0, 0.0, 1.0))
    layer.add_curve(points, fill=fill)
    before = stamps(layer)
    ops.mesh.select_none()
    layer.select_points(merge)
    assert ops.mesh.merge() == {"FINISHED"}
    layer.set_shape_style(0, has_fill=fill)
    return layer, before


def stamps(layer):
    found = _oanim.traced_line_stamps(layer.id, 0)
    return [tuple(d[:2]) for d in found["dabs"]] if found else []


for name, points, merge, closed in (("a 9", NINE, [0, 4], False), ("a 6", NINE[::-1], [6, 2], False),
                                    ("an 8 from its middle", EIGHT, [0, 4, 8], True)):
    layer, before = line(points, merge)
    now = stamps(layer)
    assert len(before) > 50 and len(now) > 0.9 * len(before), (name, len(before), len(now))
    assert max(((a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2) ** 0.5 for a, b in zip(now, now[1:])) < 20.0, (name, "all one line")
    runs = layer.shape_runs(0)
    assert len(runs) == 1 and layer.evaluated_outline(0, steps=4)[1] == closed, (name, runs, layer.evaluated_outline(0, steps=4)[1])

# Another line on from its end, the way it goes or the other
for other in ([(0.1, -0.4), (0.4, -0.5), (0.7, -0.4)], [(0.7, -0.4), (0.4, -0.5), (0.1, -0.4)]):
    layer, _ = line(NINE, [0, 4])
    alone = len(stamps(layer))
    layer.add_curve(other)
    ops.mesh.select_none()
    places = [tuple(p[:2]) for p in layer.points]
    ends = [i for i, p in enumerate(places) if abs(p[0] - 0.1) < 1e-4 and abs(p[1] + 0.4) < 1e-4]
    assert len(ends) == 2, places
    layer.select_points(ends)
    assert ops.mesh.merge() == {"FINISHED"} and layer.shape_count == 1, layer.shape_count
    assert len(stamps(layer)) > alone * 1.2, (alone, len(stamps(layer)))

# In a file where the line goes on in another curve from its end, which it only shares a point with
layer, _ = line(NINE, [0, 4])
whole = len(stamps(layer))
folder = tempfile.mkdtemp(prefix="oanim_line_on_itself_")
path = os.path.join(folder, "nine.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
with zipfile.ZipFile(path) as z:
    entries = {name: z.read(name) for name in z.namelist()}
data = json.loads(entries["document.json"])
drawing = next(l for l in data["document"]["layers"] if l.get("drawing", l).get("curves"))
drawing = drawing.get("drawing", drawing)
curve = drawing["curves"][0]
drawing["curves"].append(dict(curve, points=curve["points"][5:]))
curve["points"] = curve["points"][:6]
drawing["shapes"][0]["edges"] = [[0, 0], [0, 1], [0, 2], [0, 3], [0, 4], [1, 0]]
entries["document.json"] = json.dumps(data).encode()
with zipfile.ZipFile(path, "w") as z:
    for name, entry in entries.items():
        z.writestr(name, entry)
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {"FINISHED"}
layer = layers.active
assert layer.curve_count == 2 and len(layer.shape_runs(0)) == 1, (layer.curve_count, layer.shape_runs(0))
assert abs(len(stamps(layer)) - whole) < 0.05 * whole, (len(stamps(layer)), whole)
shutil.rmtree(folder)

# Filled, its loop is one run and its tail another, as it was
layer, _ = line(NINE, [0, 4], fill=True)
assert sorted(len(run) for run in layer.shape_runs(0)) == [2, 4], layer.shape_runs(0)
print("line on itself: ok")
