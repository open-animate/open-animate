"""The brushes that come with the app (data/brushes, next to the executable in a build): their shapes and brushes
read as built-ins with or without an asset library, in their category (Graphite Pencil in Basic), not deletable,
paintable, and saved into a file or a library without copying the shape into the library; a library shape or brush
of the same name wins. The Painting group: everyday painting brushes (Inking Brush, Coloring In Brush,
Chisel Marker, 6B Pencil on the Soft Lead stamps and the Charcoal grain, Smudging Brush). The Dry Media, Painterly and Texture groups,
on pictures by somebody else: each brush says whose, and data/brushes/CREDITS.md lists every picture that is theirs.

Run with:  OpenAnimate --background --python tests/test_brushes_shipped.py
"""

import json
import pathlib
import re
import struct
import tempfile
import zlib

import oanim

ops = oanim.ops
assets = oanim.assets


def write_png(path, size=16):
    """A small RGB PNG: a black dot on white."""
    rows = b""
    for y in range(size):
        rows += b"\0"
        for x in range(size):
            inside = (x - size / 2) ** 2 + (y - size / 2) ** 2 < (size / 3) ** 2
            rows += b"\0\0\0" if inside else b"\xff\xff\xff"

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b"")
    pathlib.Path(path).write_bytes(png)


def shapes():
    found = {}
    for b in assets.brushes():
        assert b["name"] not in found, "one shape per name: " + b["name"]
        found[b["name"]] = b["images"]
    return found


def presets():
    found = {}
    for p in assets.brush_presets(True):
        assert p["name"] not in found, "one brush per name: " + p["name"]
        found[p["name"]] = p
    return found


SHIPPED = {"Bristle Dab": 4, "Chalk": 1, "Chalk Block": 4, "Charcoal Rock": 7, "Dabbed Paint": 4, "Dry Paint": 1,
           "Flat Bristles": 1, "Graphite Pencil": 4, "Leaves": 5, "Scratches": 9, "Soft Lead": 4, "Sparse Chalk": 1,
           "Speckles": 1, "Splats": 5, "Sponge": 1}
root = pathlib.Path(tempfile.mkdtemp(prefix="oanim_shipped_"))

# --- No library: the app's own brushes are there
assert assets.library == ""
assert shapes() == SHIPPED, shapes()
pencil = presets()["Graphite Pencil"]
assert pencil["builtin"] and pencil["group"] == "Basic" and pencil["shape"] == "Graphite Pencil"
assert not pencil["shape_missing"]
b = pencil["brush"]
assert abs(b["spacing"] - 0.2) < 1e-6 and abs(b["jitter"] - 6.283185) < 1e-4 and not b["mergedAlpha"] and b["randomOrder"]
assert "Basic" in assets.brush_categories()
ops.brush.preset_remove(preset="Graphite Pencil", library="1")  # a library delete is no undo step: CANCELLED either way
assert "Graphite Pencil" in presets(), "built in: never deleted"
assert assets.brush_dab_count("Graphite Pencil", 1.0, 0.1) > 0, "its images read"

# --- Painted with, and carried in a file preset
layer = oanim.data.layers.active
layer.add_curve([(-0.5, 0.0), (0.5, 0.0)])
ops.mesh.select_none()
layer.select_points([0])
assert ops.brush.preset_load(preset="Graphite Pencil", library="1") == {'FINISHED'}
assert layer.shape_brush(0)["name"] == "Graphite Pencil"
assert ops.brush.preset_add(name="Mine") == {'FINISHED'}
mine = {p["name"]: p for p in assets.brush_presets()}["Mine"]
assert mine["shape"] == "Graphite Pencil" and mine["shape_images"] == 4, "the file carries the shape's images"

# --- The Painting group: each a pen, on its stamps, its drawing settings loaded with it
group = {n: p for n, p in presets().items() if p["group"] == "Painting"}
assert sorted(group) == ["6B Pencil", "Chisel Marker", "Coloring In Brush", "Inking Brush", "Smudging Brush"], sorted(group)
assert all(p["builtin"] and not p["shape_missing"] for p in group.values())
assert group["6B Pencil"]["shape"] == "Soft Lead" and group["Inking Brush"]["shape"] == "Round (built-in)"
assert "Pencil Paper" in assets.grains() and assets.brush_dab_count("Soft Lead", 1.0, 0.1) > 0
pens = {p["name"]: p for p in oanim.wm.draw_presets()}
assert all(pens[n]["mode"] == "FREEHAND" for n in group), "library brushes draw as pens"
ops.draw.preset_load(name="Inking Brush")
s = oanim.wm.draw_settings()
assert abs(s["taper_start"] - 0.15) < 1e-4 and not s["taper_time"] and abs(s["line_width"] - 0.01) < 1e-6, s
ops.draw.preset_load(name="Chisel Marker")
s = oanim.wm.draw_settings()
assert abs(s["nib_angle"] - 90.0) < 1e-4 and abs(s["nib_direction"] - 0.49) < 1e-4, "a chisel tip: thin drawn up and down"
doc = oanim.data.document
pixel = 2.0 / doc.height
pencil_stroke = ";".join("%f,%f,%f,%f" % (-0.5 + i / 79, -0.3, 0.3 + 0.5 * (i / 79), i / 160) for i in range(80))
ops.draw.preset_load(name="6B Pencil")
ops.draw.stroke(samples=pencil_stroke, pixel=pixel)
drawn = layer.shape_count - 1
b = layer.shape_brush(drawn)
assert b["name"] == "Soft Lead" and b["grain"] and b["grainName"] == "Charcoal" and not b["grainRolling"], b
dabs = layer.shape_dabs(drawn)
assert dabs and all(abs(d[6] - 1.0) < 1e-5 for d in dabs), "the paper's tooth shows through every stamp, fully"
ops.draw.preset_load(name="Smudging Brush")
ops.draw.stroke(samples=pencil_stroke, pixel=pixel)
b = layer.shape_brush(layer.shape_count - 1)
assert b["name"] == "Round (built-in)" and b["falloff"] == 1 and b["rasterMode"] == 1 and b["wetPaint"] is True, "a smudge, kept for raster layers (Wet Paint on: saved before its switch)"

# --- The groups on somebody else's pictures: all there, painting, with their maker's name and licence
theirs = {"Dry Media": ["Chalk", "Chalk Block", "Charcoal Rock", "Soft Charcoal"],
          "Painterly": ["Bristle Dabs", "Canvas Rub", "Dry Paint", "Flat Bristles"],
          "Texture": ["Leaves", "Scratches", "Speckles", "Splatter", "Sponge"]}
folder = pathlib.Path(__file__).resolve().parent.parent / "data" / "brushes"
credits = (folder / "CREDITS.md").read_text(encoding="utf-8")
for category, names in theirs.items():
    assert sorted(n for n, p in presets().items() if p["group"] == category) == names, category
    for name in names:
        p = presets()[name]
        assert p["builtin"] and not p["shape_missing"] and assets.brush_dab_count(p["shape"], 1.0, 0.1) > 0, name
        assert not p["brush"]["grain"] or p["brush"]["grainName"] in assets.grains(), name
        saved = json.loads((folder / "Brushes" / category / (name + ".oabrush")).read_text(encoding="utf-8"))
        assert saved["author"] == "David Revoy" and saved["licence"] == "CC0 (public domain)", name
# Every picture is ours (made by a script in tools) or in the credits, and the credits list none that is gone.
OURS = {"Brush Shapes/Graphite Pencil", "Brush Shapes/Soft Lead", "Grains/Charcoal.png", "Grains/Pencil Paper.png"}
pictures = {"%s/%s" % (d, f.name) for d in ("Brush Shapes", "Grains") for f in (folder / d).iterdir()}
assert set(re.findall(r"^\| `([^`]+)`", credits, re.M)) == pictures - OURS, "data/brushes/CREDITS.md"

# --- A library: still there, alongside the library's own; saving one doesn't copy its shape in
library = root / "Library"
assert ops.preferences.asset_library_set(directory=str(library)) == {'FINISHED'}
write_png(library / "Brush Shapes" / "Dot.png")
assert ops.preferences.brushes_reload() == {'FINISHED'}
assert shapes() == {**SHIPPED, "Dot": 1}, shapes()
assert presets()["Graphite Pencil"]["builtin"]
assert ops.brush.preset_save_to_library(preset="Mine") == {'FINISHED'}
assert not (library / "Brush Shapes" / "Graphite Pencil").exists(), "the app has the shape: not copied"
assert not presets()["Mine"]["shape_missing"]

# --- The library's own of the same name wins (shape and brush), once each
(library / "Brush Shapes" / "Graphite Pencil").mkdir()
write_png(library / "Brush Shapes" / "Graphite Pencil" / "one.png")
(library / "Brushes" / "Basic").mkdir(parents=True, exist_ok=True)
(library / "Brushes" / "Basic" / "Graphite Pencil.oabrush").write_text(
    '{"brush": {"name": "Graphite Pencil", "spacing": 0.7}, "name": "Graphite Pencil", "version": 1}')
assert ops.preferences.brushes_reload() == {'FINISHED'}
assert shapes() == {**SHIPPED, "Dot": 1, "Graphite Pencil": 1}, shapes()
p = presets()["Graphite Pencil"]
assert not p["builtin"] and abs(p["brush"]["spacing"] - 0.7) < 1e-6, "the library's"
ops.brush.preset_remove(preset="Graphite Pencil", library="1")
assert not (library / "Brushes" / "Basic" / "Graphite Pencil.oabrush").exists(), "the library's can go"
assert presets()["Graphite Pencil"]["builtin"], "the app's shows again"

print("brushes_shipped: ok")
