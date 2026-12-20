"""Anti-aliasing in pixels (BrushSettings::anti_alias, saved as "antiAliasPx" with engine 4 and 5): a line saved before it kept
a level ("antiAlias": 0 hard, 1 to 4 some edge, 2 when not saved) opens as pixels (brush_edge_from_level); one saved
now keeps its own (1.6 px, the default, when not written; one saved as engine 4 1 px, its default then). The setting
takes 0 to 5 px. Minimum Width likewise:
At Least 1 Pixel saved before opens as BRUSH_MIN_WIDTH_ONE_PIXEL, and it takes 0 to 2 px.

Run with:  OpenAnimate --background --python tests/test_anti_alias_px.py
"""

import json
import os
import tempfile
import zipfile

import oanim
from oanim import _oanim

ops = oanim.ops


def close(a, b, eps=1e-5):
    return abs(a - b) <= eps


def saved_line():
    """A file with one Round line, and its document.json."""
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    oanim.data.document.frame_current = 0
    ops.layer.new()
    art = oanim.data.layers.active
    art.add_curve([(-0.5, 0.0), (0.5, 0.0)], fill=False)
    art.set_shape_style(0, line_width=0.02, line=(0.0, 0.0, 0.0, 1.0))
    path = os.path.join(tempfile.mkdtemp(prefix="oanim_aa_px_"), "line.oanim")
    assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
    with zipfile.ZipFile(path) as z:
        doc = json.loads(z.read("document.json"))
    return path, doc


def brushes(doc):
    layers = doc["layers"] if "layers" in doc else doc["document"]["layers"]
    return [shape["style"]["brush"] for layer in layers if "drawing" in layer
            for shape in layer["drawing"]["shapes"]]


def opened_with(doc, change, key="antiAliasPx"):
    """The file with each line's brush changed by `change`, opened: its line's Anti-aliasing (or `key`)."""
    for brush in brushes(doc):
        change(brush)
    path = os.path.join(tempfile.mkdtemp(prefix="oanim_aa_px_"), "changed.oanim")
    with zipfile.ZipFile(path, "w") as out:
        out.writestr("document.json", json.dumps(doc))
    assert ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
    art = [l for l in oanim.data.layers if l.shape_count][0]
    return art.shape_brush(0)[key]


path, doc = saved_line()
saved = brushes(doc)
assert saved and all(b["engine"] == 5 for b in saved), saved
# The pens that come with the app keep their own 2.5 px (data/brushes), written with the line.
INK = 2.5
assert all(close(b["antiAliasPx"], INK) and "antiAlias" not in b for b in saved), saved

# Saved now: its own pixels, or 1.6 (the default) when not written; saved as engine 4, 1 (its default) when not written.
assert close(opened_with(json.loads(json.dumps(doc)), lambda b: None), INK)
assert close(opened_with(json.loads(json.dumps(doc)), lambda b: b.pop("antiAliasPx")), 1.6)
assert close(opened_with(json.loads(json.dumps(doc)), lambda b: (b.pop("antiAliasPx"), b.update(engine=4))), 1.0)
assert close(opened_with(json.loads(json.dumps(doc)), lambda b: b.update(engine=4)), INK)
assert close(opened_with(json.loads(json.dumps(doc)), lambda b: b.update(antiAliasPx=3.25)), 3.25)

# Saved before (engine 3): each level opens as pixels: none hard, the others some edge in the setting's range, and no
# level written as level 2.
got = {}
for level in (0, 1, 2, 3, 4, None):
    def old(b, level=level):
        b["engine"] = 3
        b.pop("antiAliasPx")
        if level is not None:
            b["antiAlias"] = level
    got[level] = opened_with(json.loads(json.dumps(doc)), old)
assert close(got[0], 0.0), got
assert all(0.0 < got[k] <= 5.0 for k in (1, 2, 3, 4)), got
assert close(got[None], got[2]), got
# Each level a softer edge than the one before it.
assert got[0] < got[1] < got[2] < got[3] <= got[4], got
assert all(close(got[k], _oanim.brush_edge_from_level(k)) for k in (0, 1, 2, 3, 4)), got

# The setting: 0 to 5 px.
assert ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
art = [l for l in oanim.data.layers if l.shape_count][0]
oanim.data.layers.active = art
ops.mesh.select_all()
for value, want in (("0.4", 0.4), ("9", 5.0), ("-2", 0.0)):
    assert ops.brush.setting_set(setting="antiAliasPx", value=value) == {"FINISHED"}
    assert close(art.shape_brush(0)["antiAliasPx"], want), (value, art.shape_brush(0)["antiAliasPx"])

# Minimum Width: At Least 1 Pixel saved before it opens as about a pixel (off as 0); its own pixels kept; held to 0-2 px.
assert close(opened_with(json.loads(json.dumps(doc)), lambda b: None, "minWidthPx"), 0.0)
one_pixel = opened_with(json.loads(json.dumps(doc)), lambda b: b.update(atLeastOnePixel=True), "minWidthPx")
assert 0.9 <= one_pixel <= 1.2, one_pixel
assert close(opened_with(json.loads(json.dumps(doc)), lambda b: b.update(atLeastOnePixel=False), "minWidthPx"), 0.0)
assert close(opened_with(json.loads(json.dumps(doc)), lambda b: b.update(minWidthPx=0.7, atLeastOnePixel=True),
                         "minWidthPx"), 0.7)
assert ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
art = [l for l in oanim.data.layers if l.shape_count][0]
oanim.data.layers.active = art
ops.mesh.select_all()
for value, want in (("0.5", 0.5), ("3", 2.0), ("-1", 0.0)):
    assert ops.brush.setting_set(setting="minWidthPx", value=value) == {"FINISHED"}
    assert close(art.shape_brush(0)["minWidthPx"], want), (value, art.shape_brush(0)["minWidthPx"])

print("test_anti_alias_px: OK")
