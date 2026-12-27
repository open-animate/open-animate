"""Brushes: the asset library (Brush Shapes, Brushes by category), a folder's own files left alone, and
shapes painted with a brush.

Run with:  OpenAnimate --background --python tests/test_brushes.py
"""

import json
import os
import pathlib
import struct
import tempfile
import zlib

import _oanim
import oanim


def write_png(path, size=16, color=(0, 0, 0)):
    """A small RGB PNG: a dot of `color` on white, like an ink brush's picture."""
    rows = b""
    for y in range(size):
        rows += b"\0"
        for x in range(size):
            inside = (x - size / 2) ** 2 + (y - size / 2) ** 2 < (size / 3) ** 2
            rows += bytes(color) if inside else b"\xff\xff\xff"

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b"")
    pathlib.Path(path).write_bytes(png)


root = pathlib.Path(tempfile.mkdtemp(prefix="oanim_brushes_"))

# --- A new library --------------------------------------------------------------------------------
assert oanim.assets.library == "", "tests start with no asset library"
# The shapes that come with the app (data/brushes) and how many pictures each has: test_brushes_shipped.py
SHIPPED_IMAGES = {"Bristle Dab": 4, "Chalk": 1, "Chalk Block": 4, "Charcoal Rock": 7, "Dabbed Paint": 4, "Dry Paint": 1,
                  "Flat Bristles": 1, "Graphite Pencil": 4, "Leaves": 5, "Scratches": 9, "Soft Lead": 4, "Sparse Chalk": 1,
                  "Speckles": 1, "Splats": 5, "Sponge": 1}
SHIPPED = sorted(SHIPPED_IMAGES)
assert [b["name"] for b in oanim.assets.brushes()] == SHIPPED
fresh = root / "Fresh"
assert oanim.ops.preferences.asset_library_set(directory=str(fresh)) == {'FINISHED'}
assert (fresh / "Brush Shapes").is_dir() and (fresh / "Brushes").is_dir()
assert json.loads((fresh / "library.json").read_text())["version"] == 2
assert os.path.samefile(oanim.assets.library, fresh)
assert [b["name"] for b in oanim.assets.brushes()] == SHIPPED
lib = {p["name"]: p for p in oanim.assets.brush_presets(True)}
assert sorted(lib) == ["6B Pencil", "Bristle Dabs", "Canvas Rub", "Chalk", "Chalk Block", "Charcoal Rock", "Chisel Marker",
                       "Coloring In Brush", "Dry Paint", "Flat Bristles", "Graphite Pencil", "Hard Round", "Ink", "Inking Brush",
                       "Leaves", "Marker", "Mouse", "Pencil", "Scratches", "Smudging Brush", "Soft Charcoal", "Soft Round",
                       "Speckles", "Splatter", "Sponge", "Tapered"], "the built-in brushes"
assert lib["Hard Round"]["group"] == "Basic" and lib["Hard Round"]["builtin"]
assert oanim.ops.brush.preset_remove(preset="Hard Round", library="1") == {'CANCELLED'}, "built in"

# Shapes are plain PNGs, or folders of them.
write_png(fresh / "Brush Shapes" / "Dot.png")
(fresh / "Brush Shapes" / "Pair").mkdir()
write_png(fresh / "Brush Shapes" / "Pair" / "a.png")
write_png(fresh / "Brush Shapes" / "Pair" / "b.png")
(fresh / "Brush Shapes" / "notes.txt").write_text("not a shape")
assert oanim.ops.preferences.brushes_reload() == {'FINISHED'}
assert {b["name"]: b["images"] for b in oanim.assets.brushes()} == {**SHIPPED_IMAGES, "Dot": 1, "Pair": 2}

# --- A folder that already has brushes in it --------------------------------------------------------
# Picking a folder with its own Brushes folder and no library.json leaves what is there alone.
library = root / "Library"
(library / "Brushes" / "Mine").mkdir(parents=True)
(library / "Brushes" / "Mine" / "keep.txt").write_text("someone's own files")
write_png(library / "Brushes" / "loose.png")
assert oanim.ops.preferences.asset_library_set(directory=str(library)) == {'FINISHED'}
assert (library / "Brushes" / "Mine" / "keep.txt").read_text() == "someone's own files"
assert (library / "Brushes" / "loose.png").is_file(), "nothing in the folder is moved or deleted"
assert not (library / "Brushes (old)").exists()
assert json.loads((library / "library.json").read_text())["version"] == 2

# Shapes and brush files the library holds: a picture, a folder of pictures, and a brush using one.
shapes = library / "Brush Shapes"
write_png(shapes / "Ink.png")
(shapes / "Hair").mkdir()
write_png(shapes / "Hair" / "1.png")
write_png(shapes / "Hair" / "2.png")
(library / "Brushes" / "Other").mkdir()
(library / "Brushes" / "Other" / "Ink.oabrush").write_text(json.dumps(
    {"version": 1, "name": "Ink", "brush": {"name": "Ink", "align": True, "jitter": 0.0, "spacing": 0.1}}))
assert oanim.ops.preferences.brushes_reload() == {'FINISHED'}
names = {b["name"]: b for b in oanim.assets.brushes()}
assert sorted(names) == sorted(SHIPPED + ["Hair", "Ink"]), sorted(names)
assert names["Hair"]["images"] == 2
lib = {p["name"]: p for p in oanim.assets.brush_presets(True)}
ink = lib["Ink"]["brush"]
assert lib["Ink"]["shape"] == "Ink" and lib["Ink"]["group"] == "Other"
assert ink["align"] and ink["jitter"] == 0.0 and abs(ink["spacing"] - 0.1) < 1e-6
# Read again, nothing changes.
assert oanim.ops.preferences.brushes_reload() == {'FINISHED'}
assert len(oanim.assets.brush_presets(True)) == len(lib) and len(oanim.assets.brushes()) == len(SHIPPED) + 2

# --- Dabs along a line ------------------------------------------------------------------------
# A line 1 long and 0.1 wide, at the default spacing (25% of the width): a dab every 0.025.
assert oanim.assets.brush_dab_count("Ink", 1.0, 0.1) == 41, oanim.assets.brush_dab_count("Ink", 1.0, 0.1)

# --- Shapes with a brush ------------------------------------------------------------------------
layer = oanim.data.layers.active
layer.add_curve([(-0.5, -0.5), (0.5, -0.5), (0.5, 0.5), (-0.5, 0.5)], closed=True, fill=True)
layer.add_curve([(1.0, 0.0), (1.5, 0.2)])
assert layer.shape_brush(0)["name"] == "Round (built-in)", "lines start with the Draw tool's pen, Ink: the Round tip"

oanim.ops.mesh.select_none()
assert oanim.ops.mesh.brush_set(brush="Ink") == {'CANCELLED'}, "nothing selected"
layer.select_points([0])
assert oanim.ops.brush.setting_set(setting="spacing", value="0.5") == {'FINISHED'}
assert oanim.ops.mesh.brush_set(brush="Ink") == {'FINISHED'}
b = layer.shape_brush(0)
assert b["name"] == "Ink" and abs(b["spacing"] - 0.5) < 1e-6, "a shape changes only the shape"
assert layer.shape_brush(1)["name"] == "Round (built-in)", "unselected shapes keep theirs"
assert oanim.ops.mesh.brush_set(brush="Nope") == {'CANCELLED'}
# A preset brings its settings.
assert oanim.ops.brush.preset_load(preset="Ink", library="1") == {'FINISHED'}
b = layer.shape_brush(0)
assert b["name"] == "Ink" and b["align"] and abs(b["spacing"] - 0.1) < 1e-6

oanim.ops.ed.undo()
oanim.ops.ed.undo()
assert layer.shape_brush(0)["name"] == "Round (built-in)"
oanim.ops.ed.redo()
oanim.ops.ed.redo()
assert layer.shape_brush(0)["name"] == "Ink"

# Saved and opened with the document.
path = str(root / "brushed.oanim")
assert oanim.ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
oanim.ops.mesh.select_all()
assert oanim.ops.mesh.brush_set(brush="") == {'FINISHED'}
assert layer.shape_brush(0)["name"] == ""
assert oanim.ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}
layer = oanim.data.layers.active
b = layer.shape_brush(0)
assert b["name"] == "Ink" and b["align"] and abs(b["spacing"] - 0.1) < 1e-6, b
assert layer.shape_brush(1)["name"] == "Round (built-in)"

# --- Dabs stick to the artwork -------------------------------------------------------------------
# A brushed line drawn on the setup frame, then animated: on frame 10 its middle point moves right, stretching the
# first segment and squashing the second. The Traced engine lays the stamps on the setup line and carries each onto
# the line shown at the same place on its curve: none slides past the point between the segments, none is added or
# lost, and they keep their order.
doc = oanim.data.document
doc.auto_key = True
doc.frame_current = 0
layer.add_curve([(0.0, 2.0), (1.0, 2.0), (2.0, 2.0)])
shape = layer.shape_count - 1
first = layer.point_count - 3
oanim.ops.mesh.select_none()
layer.select_points([first])
assert oanim.ops.mesh.brush_set(brush="Ink") == {'FINISHED'}
# Carried (the default fills in: tests/test_stamp_animation.py).
assert oanim.ops.brush.setting_set(setting="animMiddle", value="0", target="SHAPES") == {'FINISHED'}
rest = _oanim.layer_shape_dabs(layer.id, shape)
assert len(rest) > 20 and all(a == 1.0 for x, y, a in rest)
doc.frame_current = 10
layer.set_point(first + 1, (1.4, 2.0))
moved = _oanim.layer_shape_dabs(layer.id, shape)
assert len(moved) == len(rest), "the same dabs"
assert all(abs(y - 2.0) < 1e-5 for x, y, a in moved), "on the line"
assert all(b[0] >= a[0] for a, b in zip(moved, moved[1:])), "in order"
assert abs(moved[0][0]) < 1e-4 and abs(moved[-1][0] - 2.0) < 1e-4, (moved[0], moved[-1])
for (x0, _, _), (x1, _, _) in zip(rest, moved):
    if abs(x0 - 1.0) > 0.02:
        assert (x0 < 1.0) == (x1 < 1.4), ("each dab stays on its segment", x0, x1)
    # Close to its share of the segment's length too (the curve's own pace along it is a little uneven).
    expected = x0 * 1.4 if x0 <= 1.0 else 1.4 + (x0 - 1.0) * 0.6
    assert abs(x1 - expected) < 0.06, ("each dab keeps its place on the line", x0, x1, expected)
# Back on the setup frame, the line is as drawn.
doc.frame_current = 0
assert _oanim.layer_shape_dabs(layer.id, shape) == rest

print("Brush tests passed")
