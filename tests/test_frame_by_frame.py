"""Frame-by-frame layers (anim/frame_by_frame.hh): drawings by id shown in blocks, New / Duplicate / Duplicate Empty and
Step, holds, a drawing made by drawing where nothing is shown, one edited in Edit wherever it is shown, undo, save, open.

Run with:  OpenAnimate --background --python tests/test_frame_by_frame.py
"""

import math
import os
import tempfile

import oanim

ops, wm = oanim.ops, oanim.wm
FIN, NO = {'FINISHED'}, {'CANCELLED'}


def fresh(kind="vector"):
    global doc, layers, layer
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc, layers = oanim.data.document, oanim.data.layers
    doc.auto_key = True
    doc.frame_current = 0
    assert getattr(ops.layer, "new_fbf_" + kind)() == FIN
    layer = layers.active
    assert layer.frame_by_frame
    ops.draw.preset_load(name="Ink")


def go(frame):
    doc.frame_current = frame


def stroke(y=0.0):
    rows = ["%f,%f,0.6,%f" % (-0.3 + 0.6 * i / 39, y + 0.05 * math.sin(i / 6), i / 100) for i in range(40)]
    return ops.draw.stroke(samples=";".join(rows), pixel=2.0 / 1080)


def blocks():
    return [(b["start"], b["length"], b["drawing"]) for b in layer.exposures]


def height():
    """The first point's height: which drawing shows."""
    return round(layer.points[0][1], 3) if layer.point_count else None


# --- Drawing where nothing is shown makes a drawing there, and goes into Edit ------------------------------------------
fresh()
assert blocks() == [] and layer.drawings == []
go(5)
assert wm.edit_mode() == "EDIT_FRAME_0", "drawing is what the layer is for"
wm.set_edit_mode("POSE")
assert stroke(0.1) == FIN
assert wm.edit_mode() == "EDIT_FRAME_0"
assert blocks() == [(5, None, 1)], blocks()
assert [d["name"] for d in layer.drawings] == ["Drawing 1"]
first = height()
assert abs(first - 0.1) < 0.02
count = layer.point_count
go(4)
assert layer.point_count == 0
go(40)
assert height() == first and wm.edit_mode() == "EDIT_FRAME_0"
# In Pose it isn't drawn on.
wm.set_edit_mode("POSE")
assert stroke(0.3) == NO and layer.point_count == count

# --- New goes after the one shown, or splits the hold; Step is how long ------------------------------------------------
go(5)
assert ops.fbf.drawing_new() == FIN
assert doc.frame_current == 7 and wm.edit_mode() == "EDIT_FRAME_0" and layer.point_count == 0
assert blocks() == [(5, 2, 1), (7, None, 2)], blocks()
assert stroke(0.2) == FIN
second = height()
assert ops.fbf.step_set(step="3") == FIN
assert ops.fbf.drawing_new() == FIN
assert doc.frame_current == 10 and stroke(0.3) == FIN
assert blocks() == [(5, 2, 1), (7, 3, 2), (10, None, 3)], blocks()
# Mid-hold it splits the hold there.
go(8)
assert ops.fbf.drawing_new(mode="DUPLICATE") == FIN
assert doc.frame_current == 8 and height() == second
assert blocks() == [(5, 2, 1), (7, 1, 2), (8, 2, 4), (10, None, 3)], blocks()
assert [d["name"] for d in layer.drawings if d["id"] == 4] == ["Drawing 3"], "numbered in the order they are shown"
# The copy is its own.
assert stroke(-0.3) == FIN
more = layer.point_count
go(7)
assert layer.point_count < more and height() == second
# Later drawings move along where there is no room.
assert ops.fbf.drawing_new(step="4") == FIN
assert blocks() == [(5, 2, 1), (7, 1, 2), (8, 4, 5), (12, 2, 4), (14, None, 3)], blocks()
layer.exposure_set(5, length=2)

# --- One edited in Edit changes wherever it is shown, and nothing is keyed -----------------------------------------------
fresh()
go(1)
assert stroke(0.1) == FIN
go(3)
assert ops.fbf.drawing_new(here="1") == FIN
assert stroke(0.2) == FIN
go(5)
assert ops.fbf.drawing_new(here="1") == FIN
layer.exposure_set(5, drawing=1)
assert blocks() == [(1, 2, 1), (3, 2, 2), (5, None, 1)], blocks()
go(6)
wm.set_edit_mode("EDIT_FRAME_0")
layer.set_point(0, (-0.5, 0.45))
ops.mesh.select_none()
go(1)
assert abs(layer.points[0][1] - 0.45) < 1e-4
go(3)
assert abs(layer.points[0][1] - 0.2) < 0.02
assert not layer.keyframes("points[0].pos")
# In Pose its points stay where they were drawn.
wm.set_edit_mode("POSE")
before = layer.points
layer.set_point(0, (0.0, 0.0))
ops.mesh.select_none()
assert layer.points == before
# The layer itself is keyed as any.
layer.location_x = 0.25
ops.mesh.select_none()
assert layer.keyframes("position") and layer.points == before

# --- Holds: the rest moved along, or cut into ----------------------------------------------------------------------------
assert ops.fbf.hold_set(frame="1", length="4") == FIN
assert blocks() == [(1, 4, 1), (5, 2, 2), (7, None, 1)], blocks()
assert ops.fbf.hold_set(frame="1", length="5", push="0") == FIN
assert blocks() == [(1, 5, 1), (6, 1, 2), (7, None, 1)], blocks()
assert ops.fbf.hold_set(frame="1", length="3", push="0") == FIN
assert blocks() == [(1, 3, 1), (4, 3, 2), (7, None, 1)], blocks()
assert ops.fbf.hold_set(frame="1", length="0") == NO

# --- Undo and redo -----------------------------------------------------------------------------------------------------
go(4)
seen = height()
go(20)
assert ops.ed.undo() == FIN
assert blocks() == [(1, 5, 1), (6, 1, 2), (7, None, 1)], blocks()
assert ops.ed.redo() == FIN
go(4)
assert height() == seen and blocks()[1] == (4, 3, 2)
wm.set_edit_mode("EDIT_FRAME_0")
points = layer.point_count
assert stroke(-0.2) == FIN
assert layer.point_count > points
go(30)
assert ops.ed.undo() == FIN
assert doc.frame_current == 4 and layer.point_count == points, "undone where it was drawn"
assert ops.ed.redo() == FIN and layer.point_count > points
assert ops.ed.undo() == FIN

# --- Names, marks, deleting ----------------------------------------------------------------------------------------------
assert ops.fbf.drawing_rename(drawing="2", name="Squash") == FIN
assert ops.fbf.mark_set(drawing="Squash", mark="KEY") == FIN
assert layer.drawings[1] == {"id": 2, "name": "Squash", "mark": "KEY"}, layer.drawings
kept = blocks()

# --- Saved and opened --------------------------------------------------------------------------------------------------------
path = os.path.join(tempfile.mkdtemp(), "frames.oanim")
shown = {}
for f in (0, 1, 4, 7, 30):
    go(f)
    shown[f] = layer.points
assert ops.wm.save_as_mainfile(filepath=path) == FIN
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN
doc, layers = oanim.data.document, oanim.data.layers
layer = [l for l in layers.all() if l.frame_by_frame][0]
assert blocks() == kept and layer.drawings[1] == {"id": 2, "name": "Squash", "mark": "KEY"}
for f, points in shown.items():
    go(f)
    assert len(points) == layer.point_count, f
    assert all(math.dist(a[:2], b[:2]) < 1e-4 for a, b in zip(points, layer.points)), f
layers.active = layer
go(5)
assert ops.fbf.drawing_delete() == FIN
assert blocks() == [(1, 3, 1), (7, None, 1)] and layer.point_count == 0
assert [d["id"] for d in layer.drawings] == [1, 3], "the spare is kept"

# --- A plain layer made frame by frame: its artwork the one drawing, on every frame -----------------------------------------
fresh()
ops.layer.new()
layer = layers.active
layer.add_curve([(-0.5, 0.0), (0.5, 0.0)])
go(10)
layer.set_point(0, (-0.5, 0.4))
ops.mesh.select_none()
go(0)
assert ops.layer.convert_to_fbf() == FIN
assert layer.frame_by_frame and blocks() == [(0, None, 1)]
go(10)
assert abs(layer.points[0][1]) < 1e-6 and not layer.keyframes("points[0].pos")
assert ops.fbf.drawing_new(here="1") == FIN and layer.point_count == 0
go(9)
assert layer.point_count == 2
# Not one a deform bends by.
ops.layer.new()
cage = layers.active
cage.name = "Cage"
cage.add_primitive("BOX", [(-0.8, -0.6), (0.8, 0.6)])
ops.layer.new()
art = layers.active
art.add_curve([(-0.5, 0.0), (0.5, 0.0)])
ops.object.modifier_add(type="CAGE_DEFORM")
art.modifier_set(0, layer="Cage", shape=cage.shapes[0][0])
layers.active = cage
assert ops.layer.convert_to_fbf() == NO and not cage.frame_by_frame

# --- Raster: each drawing its own picture --------------------------------------------------------------------------------------
fresh("raster")
ops.brush.setting_set(setting="drawSize", value="0.03", target="TOOL")
ops.brush.setting_set(setting="stabilizeWindow", value="0", target="TOOL")


def flat(y):
    rows = ["%f,%f,1,%f" % (-0.3 + 0.6 * i / 39, y, i / 100) for i in range(40)]
    assert ops.draw.stroke(samples=";".join(rows)) == FIN


go(1)
flat(0.1)
assert ops.fbf.drawing_new() == FIN and doc.frame_current == 3
flat(-0.1)
assert layer.raster_pixel(0, -0.1)[3] > 0.9 and layer.raster_pixel(0, 0.1)[3] == 0
go(2)
assert layer.raster_pixel(0, 0.1)[3] > 0.9 and layer.raster_pixel(0, -0.1)[3] == 0
assert ops.wm.save_as_mainfile(filepath=path) == FIN
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN
doc, layers = oanim.data.document, oanim.data.layers
layer = [l for l in layers.all() if l.frame_by_frame][0]
assert blocks() == [(1, 2, 1), (3, None, 2)]
go(2)
assert layer.raster_pixel(0, 0.1)[3] > 0.9 and layer.raster_pixel(0, -0.1)[3] == 0
go(3)
assert layer.raster_pixel(0, -0.1)[3] > 0.9 and layer.raster_pixel(0, 0.1)[3] == 0
print("frame by frame: ok")
