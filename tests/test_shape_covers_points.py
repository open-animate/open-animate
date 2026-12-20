"""A shape is its connected points (the spec's shape tree): a segment an edit left out of every shape joins the shape it
touches, after every operator, at every undo step and on open (drawing_shapes_cover). The case found: a piece of a fill
with no line (as Separate leaves one), extruded (Extrude grew only shapes with no fill), then closed with F: the curve
was closed but its shape stopped a segment short, so the loop never filled. A segment touching no shape stays bare.

Run with:  OpenAnimate --background --python tests/test_shape_covers_points.py
"""

import json
import os
import tempfile
import zipfile

import oanim

ops = oanim.ops


def piece(fill, line):
    """A new layer with an open run of three points whose shape has the look given, its last point extruded."""
    ops.layer.new()
    L = oanim.data.layers.active
    L.add_curve([(0.0, 0.0), (1.0, 0.0), (1.0, 1.0)])
    L.set_shape_style(0, has_fill=fill, has_outline=line)
    ops.mesh.select_none()
    L.select_points([2])
    L.extrude_selected()
    L.move_points((-1.0, 0.0))
    return L


def covers_all(L, s=0):
    return sorted(map(tuple, (e for run in L.shape_runs(s) for e in run))) == [(0, k) for k in range(4)]


# --- Extrude, then F: the loop is closed, its shape goes all the way round and fills ---------------------------------
for fill, line in ((True, False), (True, True), (False, True)):
    L = piece(fill, line)
    ops.mesh.select_none()
    L.select_points([0, 3])
    assert ops.mesh.make_segment() == {'FINISHED'}
    assert L.shape_count == 1, L.shape_count
    assert covers_all(L), (fill, line, L.shape_runs(0))
    assert L.shape_outline(0, 1)[1], "the shape is closed"
    assert L.shape_style(0)["has_fill"], "and filled"
    # Dissolving a point keeps it closed and filled.
    ops.mesh.select_none()
    L.select_points([1])
    assert ops.mesh.dissolve_points() == {'FINISHED'}
    assert L.shape_outline(0, 1)[1] and L.shape_style(0)["has_fill"], L.shape_runs(0)

# --- On open: a shape a segment short (as files saved before this) is drawn round it; a bare curve stays bare -------
ops.wm.read_homefile()
L = oanim.data.layers.active
L.name = "Loop"
L.add_curve([(0.0, 0.0), (1.0, 0.0), (1.0, 1.0), (0.0, 1.0)], closed=True, fill=True)
ops.layer.new()
B = oanim.data.layers.active
B.name = "Bare"
B.add_curve([(3.0, 0.0), (4.0, 0.0)])
folder = tempfile.mkdtemp()
path = os.path.join(folder, "short.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
with zipfile.ZipFile(path) as z:
    entries = {n: z.read(n) for n in z.namelist()}
saved = json.loads(entries["document.json"])
doc = saved["document"]


def layer_json(ls, name):
    for l in ls:
        if l.get("name") == name:
            return l
        found = layer_json(l.get("children", []), name)
        if found:
            return found
    return None


loop = layer_json(doc["layers"], "Loop")["drawing"]
edges = loop["shapes"][0]["edges"]
assert len(edges) == 4, edges
loop["shapes"][0]["edges"] = edges[:3]
layer_json(doc["layers"], "Bare")["drawing"]["shapes"] = []
entries["document.json"] = json.dumps(saved).encode()
with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
    for n, data in entries.items():
        z.writestr(n, data)
assert ops.wm.open_mainfile(filepath=path) == {'FINISHED'}
loop_layer = next(l for l in oanim.data.layers.all() if l.name == "Loop")
bare_layer = next(l for l in oanim.data.layers.all() if l.name == "Bare")
assert covers_all(loop_layer), loop_layer.shape_runs(0)
assert loop_layer.shape_outline(0, 1)[1] and loop_layer.shape_style(0)["has_fill"]
assert bare_layer.shape_count == 0 and bare_layer.curve_count == 1, "a curve touching no shape stays bare"
os.remove(path)
os.rmdir(folder)

print("shape covers points OK")
