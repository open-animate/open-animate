"""Files carry the tips and papers their brushes draw with (src/assets/brush_carry.*): opened where the asset library
doesn't have them, or has other pictures under their names, a line keeps its brush.

Run with:  OpenAnimate --background --python tests/test_brush_carried.py
"""

import json
import math
import pathlib
import shutil
import struct
import tempfile
import zipfile
import zlib

import _oanim
import oanim

ops = oanim.ops
root = pathlib.Path(tempfile.mkdtemp(prefix="oanim_carried_"))
PS = 2.0 / 1080.0


def png(value, size=12):
    """A grey square with a dot of `value` in it, so each value is its own file."""
    rows = b"".join(b"\0" + bytes(value if (x, y) == (5, 5) else 90 for x in range(size)) for y in range(size))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 0, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def library(name, tips={}, papers={}):
    folder = root / name
    (folder / "Grains").mkdir(parents=True)
    for tip, pictures in tips.items():
        (folder / "Brush Shapes" / tip).mkdir(parents=True)
        for i, data in enumerate(pictures):
            (folder / "Brush Shapes" / tip / f"{i + 1}.png").write_bytes(data)
    for paper, data in papers.items():
        (folder / "Grains" / f"{paper}.png").write_bytes(data)
    return folder


def use(folder):
    assert ops.preferences.asset_library_set(directory=str(folder)) == {"FINISHED"}


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def fresh():
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    ops.draw.preset_reset(name="Ink")
    ops.draw.preset_load(name="Ink")
    oanim.wm.set_draw(line_width=30 * PS)


def draw(tip, paper, y=0):
    for k, v in {"name": tip, "spacing": 0.4, "grain": 1, "grainName": paper}.items():
        tool(k, v)
    rows = ";".join("%r,%r,1.0,%r" % (8 * i * PS, (y + 20 * math.sin(i / 4)) * PS, 0.01 * i) for i in range(30))
    assert ops.draw.stroke(samples=rows, pixel=PS) == {"FINISHED"}


def layer():
    return next(l for l in oanim.data.layers if l.shape_count)


def names(s=0):
    b = layer().shape_brush(s)
    return b["name"], b["grainName"]


def stamps(s=0):
    return _oanim.traced_line_stamps(layer().id, s, PS)["stamps"]


def opened(path):
    ops.wm.read_homefile(confirmed="1")
    assert ops.wm.open_mainfile(filepath=str(path), confirmed="1") == {"FINISHED"}


def entries(path):
    with zipfile.ZipFile(path) as z:
        listed = json.loads(z.read("brush_pictures.json"))["pictures"] if "brush_pictures.json" in z.namelist() else []
        return {(p["kind"], p["name"]): [z.read(f"brush_pictures/{f}.png") for f in p["files"]] for p in listed}


def rewritten(path, to, change):
    """A copy of a file with `change`(name, bytes) made to each entry (None: left out)."""
    with zipfile.ZipFile(path) as a, zipfile.ZipFile(to, "w") as b:
        for n in a.namelist():
            data = change(n, a.read(n))
            if data is not None:
                b.writestr(n, data)
    return to


# --- Saved: each picture once, whatever draws with it ------------------------------------------------------------
home = library("home", {"Dot Tip": [png(1), png(2)], "Same Tip": [png(1)]}, {"Dot Paper": png(3)})
bare = library("bare")
use(home)
fresh()
draw("Dot Tip", "Dot Paper")
draw("Dot Tip", "Dot Paper", 60)
draw("Same Tip", "Dot Paper", 120)
before = [stamps(s) for s in range(3)]
assert len(before[0]) > 5
file = root / "a.oanim"
assert ops.wm.save_as_mainfile(filepath=str(file)) == {"FINISHED"}
assert entries(file) == {("TIP", "Dot Tip"): [png(1), png(2)], ("TIP", "Same Tip"): [png(1)],
                         ("PAPER", "Dot Paper"): [png(3)]}
with zipfile.ZipFile(file) as z:
    assert sum(n.startswith("brush_pictures/") for n in z.namelist()) == 3

# A file with only plain lines has none.
fresh()
rows = ";".join("%r,0.0,1.0,%r" % (8 * i * PS, 0.01 * i) for i in range(10))
tool("name", "")
tool("grain", 0)
tool("grainName", "")
assert ops.draw.stroke(samples=rows, pixel=PS) == {"FINISHED"}
ops.wm.save_as_mainfile(filepath=str(root / "plain.oanim"))
assert entries(root / "plain.oanim") == {}

# --- A library with other pictures under those names: the file keeps its own, under names of their own ------------
other = library("other", {"Dot Tip": [png(50)]}, {"Dot Paper": png(51)})
use(other)
opened(file)
assert names(0) == ("Dot Tip.001", "Dot Paper.001"), names(0)
assert names(0) == names(1) and names(2) == ("Same Tip", "Dot Paper.001"), (names(1), names(2))
assert [stamps(s) for s in range(3)] == before
assert _oanim.brush_pictures_at_once("Dot Tip.001", 0, False, 2) == [2, 2]
# Opened again: the same names, not more.
opened(file)
assert names(0) == ("Dot Tip.001", "Dot Paper.001"), names(0)
# And saved from here, still its own.
again = root / "again.oanim"
ops.wm.save_as_mainfile(filepath=str(again))
assert entries(again)[("TIP", "Dot Tip.001")] == [png(1), png(2)]
assert entries(again)[("PAPER", "Dot Paper.001")] == [png(3)]
assert (other / "Brush Shapes" / "Dot Tip" / "1.png").read_bytes() == png(50)

# --- Where the library has none: drawn from the file, the library left alone --------------------------------------
use(bare)
opened(again)
assert [stamps(s) for s in range(3)] == before
assert not (bare / "Brush Shapes").exists() or not any((bare / "Brush Shapes").iterdir())
assert not any((bare / "Grains").iterdir())

# --- Its brush saved to the library brings its tip and its paper ---------------------------------------------------
oanim.data.layers.active = layer()
assert ops.mesh.select_all() == {"FINISHED"}
assert ops.brush.preset_add(name="Kept", library="1", category="Mine", target="SHAPES") == {"FINISHED"}
kept = json.loads((bare / "Brushes" / "Mine" / "Kept.oabrush").read_text(encoding="utf-8"))["brush"]
tip = bare / "Brush Shapes" / kept["name"]
got = [f.read_bytes() for f in sorted(tip.iterdir())] if tip.is_dir() else [tip.with_name(tip.name + ".png").read_bytes()]
assert got in ([png(1), png(2)], [png(1)]), len(got)
assert (bare / "Grains" / (kept["grainName"] + ".png")).read_bytes() == png(3)

# --- Pictures for the person's own use: said on saving, left out of a copy when asked, and still known elsewhere --
own = library("own", {"Mine Only": [png(7)], "Dot Tip": [png(1)]}, {"Own Paper": png(8), "Dot Paper": png(3)})
(own / "Brushes" / "Other").mkdir(parents=True)
(own / "Brushes" / "Other" / "Theirs.oabrush").write_text(json.dumps(
    {"name": "Theirs", "brush": {"name": "Mine Only", "grain": True, "grainName": "Own Paper"},
     "imported": {"from": "another app"}}), encoding="utf-8")
use(own)
fresh()
draw("Mine Only", "Own Paper")
draw("Dot Tip", "Dot Paper", 60)
mine = stamps(0)
whole, without = root / "whole.oanim", root / "without.oanim"
ops.wm.save_as_mainfile(filepath=str(whole))
assert len(entries(whole)) == 4
assert ops.wm.save_copy(filepath=str(without), personal_brushes="0") == {"FINISHED"}
assert set(entries(without)) == {("TIP", "Dot Tip"), ("PAPER", "Dot Paper")}
clean = library("clean")
use(clean)
opened(whole)
assert stamps(0) == mine
oanim.data.layers.active = layer()
ops.wm.save_copy(filepath=str(root / "third.oanim"), personal_brushes="0")
assert set(entries(root / "third.oanim")) == {("TIP", "Dot Tip"), ("PAPER", "Dot Paper")}, "known without the library"

# --- A damaged or made-up list opens all the same, without what can't be read -----------------------------------
listed = {"pictures": [{"kind": "TIP", "name": "Gone", "files": [99]}, {"kind": "TIP", "name": "Not One", "files": [0]},
                       {"kind": "PAPER", "name": "\x01x", "files": [1]}, {"kind": "TIP", "name": "", "files": [1]},
                       {"kind": "TIP", "name": "Bad", "files": ["../0", -1]}, 5, {"name": "None"}]}
made = rewritten(whole, root / "made.oanim", lambda n, d: json.dumps(listed) if n == "brush_pictures.json"
                 else b"not a picture" if n == "brush_pictures/0.png" else d)
broken = rewritten(whole, root / "broken.oanim", lambda n, d: b"{[" if n == "brush_pictures.json" else d)
older = rewritten(whole, root / "older.oanim", lambda n, d: None if n.startswith("brush_pictures") else d)
for path in (made, broken, older):
    opened(path)
    assert layer().shape_count == 2 and names(0) == ("Mine Only", "Own Paper")
for name in ("Gone", "Not One", "Bad", "\x01x"):
    assert _oanim.brush_pictures_at_once(name, 0, False, 1) is None, name

shutil.rmtree(root, ignore_errors=True)
print("brush_carried: ok")
