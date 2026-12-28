"""What the asset library's folders can hold, and what is written there: a folder named as a sculpt brush or a pen is passed over; a brush
in a folder inside a folder has its copy beside it, and a pack's replaces it there; a tip goes in with its brush, its folder made, or
the brush isn't saved; and a pack's brush that the library has under a name the pack writes over comes in too.

Run with:  OpenAnimate --background --python tests/test_library_files.py
"""
import os
import pathlib
import shutil
import struct
import tempfile
import zlib

import oanim

ops = oanim.ops
DONE = {"FINISHED"}
root = pathlib.Path(tempfile.mkdtemp(prefix="oanim_library_files_"))


def library(name):
    assert ops.preferences.asset_library_set(directory=str(root / name)) == DONE
    return root / name


def setting(name, value):
    assert ops.brush.setting_set(setting=name, value=str(value), target="TOOL") == DONE


def add(name, spacing):
    ops.brush.preset_load(preset="Hard Round", library="1", target="TOOL")
    setting("spacing", spacing)
    assert ops.brush.preset_add(name=name, library="1", category="Plants", target="TOOL") == DONE


def have():
    return {(p["group"], p["name"]): round(p["brush"]["spacing"], 2) for p in oanim.assets.brush_presets(True) if not p["builtin"]}


def png(size=12):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    rows = b"".join(b"\0" + bytes(x * 20 for x in range(size)) for _ in range(size))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 0, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


# --- Folders named as files ---
for folder in ("Sculpt Brushes/Old.oasculpt", "Draw Presets/Old.oadraw", "Brushes/Old.oabrush", "Brush Shapes/Old.png"):
    (root / "folders" / folder).mkdir(parents=True)
library("folders")
assert ops.preferences.brushes_reload() == DONE
add("Leaf", .3)
assert have() == {("Plants", "Leaf"): .3}, have()
assert oanim.wm.draw_presets() and "Old" not in [p["name"] for p in oanim.wm.draw_presets()]

# --- A group in a group ---
library("friend")
add("Bark", .7)
pack = str(root / "bark.oabrushes")
assert ops.brush.export(presets='["Bark"]', library="1", filepath=pack) == DONE
for what in ("duplicate", "replace"):
    shutil.rmtree(root / "mine", ignore_errors=True)
    brushes = library("mine") / "Brushes"
    add("Bark", .3)
    (brushes / "Trees" / "Oak").mkdir(parents=True)
    os.rename(brushes / "Plants" / "Bark.oabrush", brushes / "Trees" / "Oak" / "Bark.oabrush")
    assert ops.preferences.brushes_reload() == DONE
    assert have() == {("Trees/Oak", "Bark"): .3}, have()
    if what == "duplicate":
        ops.brush.preset_duplicate(preset="Bark", library="1")
        assert have() == {("Trees/Oak", "Bark"): .3, ("Trees/Oak", "Bark.001"): .3}, have()
    else:
        assert ops.brush.import_file(filepath=pack, replace="1") == DONE
        assert have() == {("Trees/Oak", "Bark"): .7}, have()
    assert not (brushes / "Trees_Oak").exists(), (what, os.listdir(brushes))
# (One typed that isn't there is a folder of its own, as ever.)
assert ops.brush.preset_add(name="Moss", library="1", category="Wet/Dry", target="TOOL") == DONE
assert ("Wet_Dry", "Moss") in have(), have()

# --- The tip a brush is saved with ---
for how in ("no folder", "a file in its place"):
    first = library("tips")
    (first / "Brush Shapes").mkdir(exist_ok=True)
    (first / "Brush Shapes" / "One.png").write_bytes(png())
    assert ops.wm.read_homefile(confirmed="1") == DONE and ops.preferences.brushes_reload() == DONE
    ops.brush.preset_load(preset="Hard Round", library="1", target="TOOL")
    setting("name", "One")
    assert ops.brush.preset_add(name="Dots", target="TOOL") == DONE
    second = library("tips " + how)
    shapes = second / "Brush Shapes"
    shutil.rmtree(shapes, ignore_errors=True)
    if how != "no folder":
        shapes.write_bytes(b"")
    result = ops.brush.preset_save_to_library(preset="Dots", category="G")
    if how == "no folder":
        assert (shapes / "One.png").read_bytes() == png(), result
        assert list(have()) == [("G", "Dots")], have()
    else:
        assert result != DONE and not have(), (result, have())

# --- A pack's brush the library has under the name of one that is replaced ---
library("friend 2")
add("Leaf", .7)
add("Leaf.001", .3)
add("Leaf.002", .9)
pack = str(root / "leaves.oabrushes")
assert ops.brush.export(group="Plants", library="1", filepath=pack) == DONE
for mine, after in (({"Leaf": .3}, [.3, .7, .9]),
                    # (Each the same as the one before it there: all three are written over.)
                    ({"Leaf": .3, "Leaf.001": .9}, [.3, .7, .9]),
                    # (One not written over is had already.)
                    ({"Leaf": .5, "Old": .3}, [.3, .7, .9])):
    shutil.rmtree(root / "mine", ignore_errors=True)
    library("mine")
    for name, spacing in mine.items():
        add(name, spacing)
    assert ops.brush.import_file(filepath=pack, replace="1") == DONE
    assert sorted(have().values()) == after, (mine, have())

shutil.rmtree(root, ignore_errors=True)
print("library files: ok")
