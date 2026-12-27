"""Files in trouble: Save Incremental where the next name can't be looked up gives an error, not a crash; a damaged square
of a painted picture is said as the file opens; layers pasted from another window say what stayed behind; media missing as
a project is saved are still found once put beside it; a project's brushes say which of their pictures it doesn't have; and
two projects' tips of one name and size are each their own.

Run with:  OpenAnimate --background --python tests/test_file_troubles.py
"""

import json
import os
import pathlib
import re
import shutil
import struct
import tempfile
import zipfile
import zlib

import _oanim
import oanim

ops, doc, layers, wm = oanim.ops, oanim.data.document, oanim.data.layers, oanim.wm
FIN = {'FINISHED'}
HERE = os.path.dirname(os.path.abspath(__file__))
STILL = os.path.join(HERE, "data", "media", "still.png")
WORK = pathlib.Path(tempfile.mkdtemp(prefix="oanim_troubles_"))
said = lambda: " ".join(str(part) for part in wm.banner_report()[1:])


def new():
    assert ops.wm.read_homefile(confirmed="1") == FIN
    ops.layer.select_none()


# --- Save Incremental where the next name is too long to look up: an error, and the app goes on ------------------------
new()
# (Linux counts a file's name, 255 at most; Windows the whole path, 259.)
long_name = WORK / ("a" * (257 - len(str(WORK)) - 7 if os.name == "nt" else 246) + ".oanim")
assert ops.wm.save_as_mainfile(filepath=str(long_name)) == FIN
assert ops.wm.save_incremental() == {'CANCELLED'}
assert "Could not write" in said(), said()

# --- A damaged square of a painted picture -----------------------------------------------------------------------------
new()
assert ops.layer.new_raster() == FIN
picture = layers.active
picture.name = "Paint"
_oanim.layer_raster_fill(picture.id, -100, -100, 100, 100, 1.0, 0.0, 0.0, 1.0)
squares = len(_oanim.layer_raster_tiles(picture.id))
painted = WORK / "painted.oanim"
assert ops.wm.save_as_mainfile(filepath=str(painted)) == FIN
assert ops.wm.open_mainfile(filepath=str(painted), confirmed="1") == FIN
assert "damaged" not in said(), said()
with zipfile.ZipFile(painted) as z:
    entry = next(i for i in z.infolist() if i.filename.startswith("raster/"))
data = bytearray(painted.read_bytes())
name, extra = struct.unpack("<HH", data[entry.header_offset + 26:entry.header_offset + 30])
data[entry.header_offset + 30 + name + extra + entry.compress_size // 2] ^= 0x5A
damaged = WORK / "damaged.oanim"
damaged.write_bytes(data)
assert ops.wm.open_mainfile(filepath=str(damaged), confirmed="1") == FIN
assert len(_oanim.layer_raster_tiles(layers["Paint"].id)) == squares - 1
assert "This file is damaged: 1 square" in said(), said()

# --- Painted layers and packed media pasted from another window: said to have come without their pictures -------------
assert ops.wm.open_mainfile(filepath=str(painted), confirmed="1") == FIN
layers.active = layers["Paint"]
assert ops.layer.copy() == FIN
text = _oanim.copied_text()
new()
assert ops.layer.paste() == FIN
assert len(_oanim.layer_raster_tiles(layers.active.id)) == squares and "another window" not in said(), said()


def another_windows(value):
    """The same, copied by another run of the app: its session is another."""
    if isinstance(value, dict):
        return {k: v + 1 if k == "session" else another_windows(v) for k, v in value.items()}
    return [another_windows(v) for v in value] if isinstance(value, list) else value


_oanim.copied_text(json.dumps(another_windows(json.loads(text))))
new()
assert ops.layer.paste() == FIN
assert len(_oanim.layer_raster_tiles(layers.active.id)) == 0
assert "Painted pictures can't be pasted from another window" in said(), said()

new()
assert ops.media.add(filepath=STILL) == FIN
layers.active.name = "Picture"
assert ops.media.pack() == FIN
assert ops.layer.copy() == FIN
text = _oanim.copied_text()
new()
assert ops.layer.paste() == FIN
assert "another window" not in said(), said()
packed = re.search(r'packed\\*"\s*:\s*\\*"([0-9a-f]+)', text).group(1)
_oanim.copied_text(text.replace(packed, "f" * len(packed)))
new()
assert ops.layer.paste() == FIN
assert "Packed media can't be pasted from another window" in said(), said()

# --- Media missing as a project is saved, put beside it afterwards ------------------------------------------------------
(WORK / "first" / "media").mkdir(parents=True)
shutil.copy(STILL, WORK / "first" / "media" / "still.png")
new()
assert ops.media.add(filepath=str(WORK / "first" / "media" / "still.png")) == FIN
assert ops.wm.save_as_mainfile(filepath=str(WORK / "first" / "walk.oanim")) == FIN
missing = lambda: [c["missing"] for l in layers.all() if l.type == "MEDIA" for c in l.media_clips]
(WORK / "moved").mkdir()
shutil.copy(WORK / "first" / "walk.oanim", WORK / "moved")
(WORK / "first").rename(WORK / "away")
walk = str(WORK / "moved" / "walk.oanim")
assert ops.wm.open_mainfile(filepath=walk, confirmed="1") == FIN
assert missing() == [True]
assert ops.wm.save_mainfile() == FIN
shutil.copytree(WORK / "away" / "media", WORK / "moved" / "media")
assert ops.wm.open_mainfile(filepath=walk, confirmed="1") == FIN
assert missing() == [False], "the media put beside a project saved without them isn't found"


# --- A project's brushes: what of theirs it doesn't have is said; and each project's tip is its own ---------------------
def png(across, size=32):
    rows = b"".join(b"\0" + bytes(0 if (x if across else y) < size // 2 else 255 for x in range(size)) for y in range(size))
    chunk = lambda kind, d: struct.pack(">I", len(d)) + kind + d + struct.pack(">I", zlib.crc32(kind + d))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 0, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows, 0)) + chunk(b"IEND", b""))


def library(folder, across, brush):
    root = WORK / folder
    root.mkdir(exist_ok=True)
    assert ops.preferences.asset_library_set(directory=str(root)) == FIN
    for part in ("Brush Shapes", "Grains", "Brushes/Mine"):
        (root / part).mkdir(parents=True, exist_ok=True)
    for tip in ("Leaf", "Dot"):
        (root / "Brush Shapes" / (tip + ".png")).write_bytes(png(across))
    (root / "Grains" / "Tooth.png").write_bytes(png(across))
    (root / "Brushes" / "Mine" / "Grass.oabrush").write_text(json.dumps({"name": "Grass", "brush": brush}))
    ops.preferences.brushes_reload()


plain = next(p["brush"] for p in oanim.assets.brush_presets(True) if p["name"] == "Pencil")
plain = {k: v for k, v in plain.items() if k not in ("name", "grainName", "preset")}
whole = {**plain, "name": "Leaf", "grain": True, "grainName": "Tooth", "dual": {**plain, "name": "Dot"}}
projects = []
for n, brush in enumerate((whole, {**plain, "name": "Leaf"})):
    library("library%d" % n, n == 0, brush)
    new()
    assert ops.brush.preset_load(preset="Grass", library="1", target="TOOL") == FIN
    assert ops.brush.preset_add(name="Mine", target="TOOL") == FIN
    projects.append(str(WORK / ("brushes%d.oanim" % n)))
    assert ops.wm.save_as_mainfile(filepath=projects[-1]) == FIN
(WORK / "empty").mkdir()
assert ops.preferences.asset_library_set(directory=str(WORK / "empty")) == FIN
ops.preferences.brushes_reload()
notes = _oanim.brush_pack_read(projects[0])["notes"]
assert len(notes) == 1 and "without all its tips and its paper" in notes[0], notes
assert _oanim.brush_pack_read(projects[1])["notes"] == [], "a brush that is whole says nothing"
tips = []
for path in projects:
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN
    tips.append(repr(_oanim.brush_tip_coverage("Leaf", 0, "")))
assert tips[0] != tips[1], "the second project's brush draws with the first one's tip"

new()
shutil.rmtree(WORK, ignore_errors=True)
print("File troubles tests passed")
