"""Sharing brushes: packs (.oabrushes) exported and imported, with their tips and papers, who made them and their licence
(src/assets/brush_pack.*, brush.export, brush.import_file, brush.import_undo).

The windows, the menus and dragging files in need the window: checked live on a private copy.

Run with:  OpenAnimate --background --python tests/test_brush_packs.py
"""

import json
import pathlib
import shutil
import struct
import sys
import tempfile
import zipfile
import zlib

import _oanim
import oanim

ops = oanim.ops
root = pathlib.Path(tempfile.mkdtemp(prefix="oanim_packs_"))


def png(value, size=12):
    """A grey square with a dot of `value` in it, so each value is its own file."""
    rows = b"".join(b"\0" + bytes(value if (x, y) == (5, 5) else 90 for x in range(size)) for y in range(size))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 0, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def library(name):
    folder = root / name
    assert ops.preferences.asset_library_set(directory=str(folder)) == {"FINISHED"}
    return folder


def tree(folder):
    return {str(p.relative_to(folder)).replace("\\", "/"): p.read_bytes() for p in folder.rglob("*") if p.is_file()}


def presets():
    return {p["name"]: p for p in oanim.assets.brush_presets(True) if not p["builtin"]}


def write(folder, group, name, brush, **more):
    file = folder / "Brushes" / group / (name + ".oabrush")
    file.parent.mkdir(parents=True, exist_ok=True)
    file.write_text(json.dumps({"name": name, "brush": {**PLAIN, **brush}, **more}), encoding="utf-8")


def refused(path, words):
    try:
        _oanim.brush_pack_read(str(path))
    except ValueError as e:
        assert words in str(e), (words, str(e))
        return
    raise AssertionError(f"{path.name} was read")


PLAIN = next(p["brush"] for p in oanim.assets.brush_presets(True) if p["name"] == "Pencil")
PLAIN = {k: v for k, v in PLAIN.items() if k not in ("name", "grainName", "preset")}

# --- A group exported, and read whole --------------------------------------------------------------------------------
a = library("A")
(a / "Brush Shapes" / "Leaf").mkdir(parents=True)
(a / "Brush Shapes" / "Leaf" / "1.png").write_bytes(png(1))
(a / "Brush Shapes" / "Leaf" / "2.png").write_bytes(png(2))
(a / "Brush Shapes" / "Dot.png").write_bytes(png(1))
(a / "Grains").mkdir(exist_ok=True)
(a / "Grains" / "Tooth.png").write_bytes(png(3))
write(a, "Plants", "Grass", {"name": "Leaf", "spacing": 0.31, "grain": True, "grainName": "Tooth"})
write(a, "Plants", "Ivy", {"name": "Dot", "spacing": 0.4}, author="Sam", licence="by")
write(a, "Plants", "Moss", {"name": "Leaf", "spacing": 0.5, "dual": {**PLAIN, "name": "Dot"}})
write(a, "Plants", "Rake", {"name": "", "spacing": 0.5}, imported={"from": "another app"})
assert ops.preferences.brushes_reload() == {"FINISHED"}
assert set(presets()) == {"Grass", "Ivy", "Moss", "Rake"}, set(presets())
assert presets()["Grass"]["brush"]["grainName"] == "Tooth"
assert presets()["Rake"]["licence"] == "own", "another program's: for the person's own use until they say"
_oanim.brush_sharing_set(author="Rosa", licence="free")
pack = root / "Rosa's Plants é.oabrushes"
assert ops.brush.export(group="Plants", presets=json.dumps(["Grass", "Ivy", "Moss"]), name="Rosa's Plants",
                        filepath=str(pack)) == {"FINISHED"}
with zipfile.ZipFile(pack) as z:
    names = z.namelist()
    assert len(names) == len(set(names)) == 4, names  # pack.json, and 3 pictures: Dot's is Leaf's first
    about = json.loads(z.read("pack.json"))
    assert about["version"] == 1 and about["name"] == "Rosa's Plants" and about["author"] == "Rosa"
    tips = {t["name"]: [z.read(f) for f in t["files"]] for t in about["tips"]}
    assert tips == {"Leaf": [png(1), png(2)], "Dot": [png(1)]}, "byte for byte, in order"
    assert z.read(about["papers"][0]["file"]) == png(3)
    assert "imported" not in json.dumps(about)

# --- In another library: copied in, with everything they draw with ---------------------------------------------------
b = library("B")
empty = tree(b)
read = _oanim.brush_pack_read(str(pack))
assert read["kind"] == "pack" and read["notes"] == [], read["notes"]
by_name = {p["name"]: p for p in read["brushes"]}
assert list(by_name) == ["Grass", "Ivy", "Moss"]
assert (by_name["Grass"]["author"], by_name["Grass"]["licence"]) == ("Rosa", "free")
assert (by_name["Ivy"]["author"], by_name["Ivy"]["licence"]) == ("Sam", "by"), "a maker of their own is kept"
assert all(p["match"] == "new" and p["preview"] for p in read["brushes"]), "each previews before it's imported"
assert tree(b) == empty, "reading one writes nothing"
_oanim.brush_sharing_set(author="Kim")
assert ops.brush.import_file(filepath=str(pack)) == {"FINISHED"}
assert _oanim.banner_link() == ("Imported 3 brushes into Rosa's Plants", "Undo", "brush.import_undo")
got = presets()
assert [p["name"] for p in oanim.assets.brush_presets(True) if p["group"] == "Rosa's Plants"] == ["Grass", "Ivy", "Moss"]
for name in got:
    assert not got[name]["shape_missing"]
    want = by_name[name]["brush"]
    assert {k: v for k, v in got[name]["brush"].items() if k != "preset"} == {k: v for k, v in want.items() if k != "preset"}
assert (got["Grass"]["author"], got["Grass"]["licence"]) == ("Rosa", "free")
assert (b / "Brush Shapes" / "Leaf" / "2.png").read_bytes() == png(2)
assert (b / "Brush Shapes" / "Dot.png").read_bytes() == png(1)
assert (b / "Grains" / "Tooth.png").read_bytes() == png(3)
after = tree(b)

# Again: nothing new in it.
assert {(p["match"], p["there"] == p["name"]) for p in _oanim.brush_pack_read(str(pack))["brushes"]} == {("same", True)}
renamed = b / "Brushes" / "Rosa's Plants" / "Ivy.oabrush"
text = renamed.read_text(encoding="utf-8")
renamed.write_text(text.replace('"Ivy"', '"Creeper"'), encoding="utf-8")
ops.preferences.brushes_reload()
read = {p["name"]: p for p in _oanim.brush_pack_read(str(pack))["brushes"]}
assert (read["Ivy"]["match"], read["Ivy"]["there"]) == ("same", "Creeper"), "the same brush under another name says which"
renamed.write_bytes(after["Brushes/Rosa's Plants/Ivy.oabrush"])
ops.preferences.brushes_reload()
assert ops.brush.import_file(filepath=str(pack)) == {"CANCELLED"}
assert tree(b) == after

# Undone: the library as it was, but for the order file's entry.
assert ops.brush.import_undo() == {"FINISHED"}
assert presets() == {}
assert {k for k in tree(b) if k != "Brushes/groups.json"} == {k for k in empty if k != "Brushes/groups.json"}
assert not (b / "Brushes" / "Rosa's Plants").exists() and not (b / "Brush Shapes" / "Leaf").exists()
assert ops.brush.import_undo() == {"CANCELLED"}, "once"

# --- Names in use ----------------------------------------------------------------------------------------------------
# Another Grass here, and other pictures called Leaf and Tooth: kept, the pack's beside them under free names.
write(b, "Mine", "Grass", {"name": "Leaf", "spacing": 0.9})
(b / "Brush Shapes" / "Leaf.png").write_bytes(png(7))
(b / "Grains").mkdir(exist_ok=True)
(b / "Grains" / "Tooth.png").write_bytes(png(8))
ops.preferences.brushes_reload()
match = _oanim.brush_pack_read(str(pack))["brushes"][0]
assert (match["match"], match["there"]) == ("name used", "Mine")
before = tree(b)
assert ops.brush.import_file(filepath=str(pack), category="mine") == {"FINISHED"}
got = presets()
assert set(got) == {"Grass", "Grass.001", "Ivy", "Moss"}, set(got)
assert {p["group"] for p in got.values()} == {"Mine"}, "mine is the folder Mine"
order = b / "Brushes" / "groups.json"
assert not order.exists() or "mine" not in order.read_text(encoding="utf-8"), "no group of its own"
assert abs(got["Grass"]["brush"]["spacing"] - 0.9) < 1e-5
leaf, tooth = got["Grass.001"]["brush"]["name"], got["Grass.001"]["brush"]["grainName"]
assert leaf != "Leaf" and (b / "Brush Shapes" / leaf / "1.png").read_bytes() == png(1), leaf
assert tooth != "Tooth" and (b / "Grains" / (tooth + ".png")).read_bytes() == png(3), tooth
assert all(tree(b)[k] == v for k, v in before.items() if k != "Brushes/groups.json"), "nothing it had was touched"
assert ops.brush.import_undo() == {"FINISHED"}

# Replace writes over the one with its name, where it is; undone, that one's back.
assert ops.brush.import_file(filepath=str(pack), replace=True) == {"FINISHED"}
got = presets()
assert got["Grass"]["group"] == "Mine" and abs(got["Grass"]["brush"]["spacing"] - 0.31) < 1e-5 and "Grass.001" not in got
assert ops.brush.import_undo() == {"FINISHED"}
assert abs(presets()["Grass"]["brush"]["spacing"] - 0.9) < 1e-5
assert {k: v for k, v in tree(b).items() if k != "Brushes/groups.json"} == {
    k: v for k, v in before.items() if k != "Brushes/groups.json"}

# A brush changed since it came in isn't taken away by Undo, nor the tip it draws with.
assert ops.brush.import_file(filepath=str(pack), category="Kept") == {"FINISHED"}
changed = next((b / "Brushes" / "Kept").glob("Moss*.oabrush"))
data = json.loads(changed.read_text(encoding="utf-8"))
data["brush"]["spacing"] = 0.77
changed.write_text(json.dumps(data), encoding="utf-8")
assert ops.brush.import_undo() == {"FINISHED"}
kept = presets()
assert set(kept) == {"Grass", "Moss"} and not kept["Moss"]["shape_missing"], kept.keys()
assert (b / "Brush Shapes" / kept["Moss"]["brush"]["name"] / "1.png").exists()
assert not (b / "Grains" / "Tooth.001.png").exists(), "its paper, which nothing uses, goes"

# The app's own tips and papers aren't copied in: the library reads them already.
app = next(p for p in oanim.assets.brush_presets(True) if p["builtin"] and p["brush"]["name"] not in ("", "Round (built-in)"))
write(b, "Mine", "App Tip", {**app["brush"], "spacing": 0.83})
ops.preferences.brushes_reload()
shipped = root / "shipped.oabrushes"
assert ops.brush.export(presets='["App Tip"]', filepath=str(shipped)) == {"FINISHED"}
assert _oanim.brush_pack_read(str(shipped))["tips"], "in the pack, for a version without it"
c = library("C")
assert ops.brush.import_file(filepath=str(shipped)) == {"FINISHED"}
assert presets()["App Tip"]["group"] == "My Brushes", "a brush alone makes no group"
assert not any(k.startswith(("Brush Shapes/", "Grains/")) for k in tree(c)), list(tree(c))
assert ops.brush.export(group="Pens", filepath=str(root / "none.oabrushes")) == {"CANCELLED"}, "the app's own have nothing to share"

# --- Credit goes where the brush goes --------------------------------------------------------------------------------
assert ops.brush.import_file(filepath=str(pack)) == {"FINISHED"}
assert ops.brush.preset_load(preset="Ivy", library="1", target="TOOL") == {"FINISHED"}
assert ops.brush.setting_set(setting="spacing", value="0.2", target="TOOL") == {"FINISHED"}
assert ops.brush.preset_add(name="My Ivy", library="1", target="TOOL") == {"FINISHED"}
assert (presets()["My Ivy"]["author"], presets()["My Ivy"]["licence"]) == ("Sam", "by")
assert ops.brush.preset_add(name="File Ivy", target="TOOL") == {"FINISHED"}
in_file = {p["name"]: p for p in oanim.assets.brush_presets(False)}
assert (in_file["File Ivy"]["author"], in_file["File Ivy"]["licence"]) == ("Sam", "by")
ops.brush.preset_duplicate(preset="My Ivy", library="1")
assert presets()["My Ivy.001"]["author"] == "Sam"
assert ops.brush.preset_load(preset="Ink", library="1", target="TOOL") == {"FINISHED"}
assert ops.brush.preset_add(name="Plain Ink", library="1", target="TOOL") == {"FINISHED"}
assert (presets()["Plain Ink"]["author"], presets()["Plain Ink"]["licence"]) == ("", "")
assert ops.brush.preset_replace(preset="My Ivy", library="1", target="TOOL") == {"FINISHED"}
assert presets()["My Ivy"]["author"] == "", "what was in it is gone, and its credit with it"
again = root / "again.oabrushes"
assert ops.brush.export(presets='["Ivy", "Plain Ink"]', filepath=str(again), licence="own") == {"FINISHED"}
credit = {p["name"]: (p["author"], p["licence"]) for p in _oanim.brush_pack_read(str(again))["brushes"]}
assert credit == {"Ivy": ("Sam", "by"), "Plain Ink": ("Kim", "own")}, credit

# --- A project's brushes, and one brush's own file -------------------------------------------------------------------
assert ops.brush.preset_load(preset="Grass", library="1", target="TOOL") == {"FINISHED"}
assert ops.brush.preset_add(name="Project Grass", target="TOOL") == {"FINISHED"}
project = root / "Walk.oanim"
assert ops.wm.save_as_mainfile(filepath=str(project)) == {"FINISHED"}
d = library("D")
read = _oanim.brush_pack_read(str(project))
assert read["kind"] == "project" and read["name"] == "Walk"
assert [p["name"] for p in read["brushes"]] == ["File Ivy", "Project Grass"]
assert ops.wm.read_homefile() == {"FINISHED"}
assert ops.brush.import_file(filepath=str(project)) == {"FINISHED"}
assert presets()["Project Grass"]["group"] == "Walk" and presets()["File Ivy"]["author"] == "Sam"
assert tree(d)["Brush Shapes/Leaf/2.png"] == png(2)

e = library("E")
assert ops.brush.import_file(filepath=str(a / "Brushes" / "Plants" / "Grass.oabrush")) == {"FINISHED"}
assert tree(e)["Brush Shapes/Leaf/1.png"] == png(1) and tree(e)["Grains/Tooth.png"] == png(3), "found beside it"
alone = root / "Alone.oabrush"
shutil.copy(a / "Brushes" / "Plants" / "Ivy.oabrush", alone)
read = _oanim.brush_pack_read(str(alone))
assert read["kind"] == "brush" and len(read["notes"]) == 1 and "tip" in read["notes"][0], read["notes"]

# Another program's, through its importer.
_oanim.brush_importer_register("Test brushes", ["tbr"], lambda path: {
    "brushes": [{"name": "Bristle", "category": "Oils", "brush": {**PLAIN, "name": "Hair"},
                 "shape_files": ["1.png"], "shape_data": [png(40)], "imported": {"size": 3}}]})
other = root / "brushes.tbr"
other.write_bytes(b"x")
read = _oanim.brush_pack_read(str(other))
assert read["kind"] == "other" and read["brushes"][0]["licence"] == "own" and read["brushes"][0]["group"] == "Oils"
assert read["brushes"][0]["preview"]

# --- Packs nobody should trust ---------------------------------------------------------------------------------------

def pack_of(name, about, files=None):
    path = root / (name + ".oabrushes")
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("pack.json", about if isinstance(about, str) else json.dumps(about))
        for entry, data in (files or {}).items():
            z.writestr(entry, data)
    return path


def about_of(**more):
    return {"format": "Open Animate brushes", "version": 1, "name": "P",
            "brushes": [{"name": "X", "brush": {**PLAIN, "name": "T"}}], "tips": [{"name": "T", "files": ["t.png"]}], **more}


(root / "noise.oabrushes").write_bytes(b"not a zip at all")
refused(root / "noise.oabrushes", "isn't a brush pack")
refused(pack_of("newer", about_of(version=2)), "newer Open Animate")
refused(pack_of("stranger", {"brushes": []}), "isn't a brush pack")
refused(pack_of("empty", about_of(brushes=[])), "no brushes")
refused(pack_of("deep", '{"format": "Open Animate brushes", "version": 1, "brushes": ' + "[" * 200000 + "]" * 200000 + "}"),
        "isn't a brush pack")
refused(pack_of("odd", about_of(version="1", brushes={"a": 1})), "newer Open Animate")

# Wrong types, and pictures that aren't: what can be read is, and nothing else.
read = _oanim.brush_pack_read(str(pack_of("types", about_of(
    name=5, author=["x"], papers="no", tips=[3, {"name": "T", "files": ["t.png", "run.exe", 4, "../../t.png"]}],
    brushes=[None, {"name": {}, "brush": {**PLAIN, "name": "T"}}, {"name": "Y", "brush": 3}]),
    {"t.png": b"MZ this is a program", "run.exe": b"MZ"})))
assert len(read["brushes"]) == 1 and read["brushes"][0]["name"] == "Brush" and read["tips"] == {}, read
huge = bytearray(png(1))
huge[16:24] = struct.pack(">II", 60000, 60000)
assert _oanim.brush_pack_read(str(pack_of("huge", about_of(), {"t.png": bytes(huge)})))["tips"] == {}, "60000 x 60000"
assert _oanim.brush_pack_read(str(pack_of("bomb", about_of(), {"t.png": png(1) + bytes(70 << 20)})))["tips"] == {}, "70 MB"

# Names that would leave the library, or can't be files.
f = library("F")
outside = {p for p in root.rglob("*") if not p.is_relative_to(f)}
evil = pack_of("evil", about_of(
    name="../../Out", tips=[{"name": "../../../T", "files": ["t.png"]}, {"name": "CON", "files": ["t2.png"]}],
    brushes=[{"name": "..\\..\\X", "brush": {**PLAIN, "name": "../../../T"}}, {"name": "nul", "brush": {**PLAIN, "name": "CON"}},
             {"name": "a/b:c*?", "brush": {**PLAIN, "spacing": 0.61}}, {"name": "A/B:C*?", "brush": {**PLAIN, "spacing": 0.62}}]),
    {"t.png": png(50), "t2.png": png(51)})
outside.add(evil)
assert ops.brush.import_file(filepath=str(evil)) == {"FINISHED"}
assert {p for p in root.rglob("*") if not p.is_relative_to(f)} == outside, "nothing outside the library"
assert len(presets()) == 4 and all(not p["shape_missing"] for p in presets().values()), presets().keys()
for name, want in (("CON", "_CON"), ("nul.txt", "_nul.txt"), ("..", "Brush"), ("a.", "a"), (" ", "Brush"), ("x\ny", "xy"),
                   ("com1", "_com1"), ("a/b\\c", "a_b_c"), ("é" * 60, "é" * 40), ("Комета", "Комета")):
    assert _oanim.brush_name_for_file(name) == want, (name, _oanim.brush_name_for_file(name))

# A name with the mark a preview's pictures go under can't reach another's.
read = _oanim.brush_pack_read(str(pack_of("guest", about_of(brushes=[{"name": "G", "brush": {**PLAIN, "name": "\x011/T"}}]),
                                          {"t.png": png(1)})))
assert "\x01" not in read["brushes"][0]["brush"]["name"]

# --- Without a library -----------------------------------------------------------------------------------------------
assert ops.brush.import_file(filepath=str(root / "gone.oabrushes")) == {"CANCELLED"}
assert ops.brush.export(presets='["X"]') == {"CANCELLED"}, "no filepath without a window"
shutil.rmtree(root, ignore_errors=True)

# --- What a damaged or odd file could do --------------------------------------------------------------------------------
# A library brush whose name isn't text goes by its file's, one nested thousands deep is read as far as a brush goes.
d = library("D")
write(d, "Pens", "Good", {})
(d / "Brushes" / "Pens" / "Bad.oabrush").write_text(json.dumps({"name": 5, "brush": PLAIN}))
(d / "Brushes" / "Pens" / "Deep.oabrush").write_text('{"name": "Deep", "brush": ' + '{"dual": ' * 5000 + "{}" + "}" * 5000 + "}")
assert ops.preferences.brushes_reload() == {"FINISHED"}
assert {"Good", "Bad"} <= set(presets()), set(presets())

# A pack's 1e39 (a number there, infinity here) is the setting's own start.
for key in ("jitter", "spacing", "tipAngle", "layerScale"):
    odd = json.dumps(about_of(brushes=[{"name": "Inf", "brush": {**PLAIN, key: "@"}}], tips=[])).replace('"@"', "1e39")
    value = _oanim.brush_pack_read(str(pack_of("inf", odd)))["brushes"][0]["brush"][key]
    assert abs(value) < 1e6, (key, value)

# Two brushes of one name in a pack, replacing: one takes the library's place, the other goes beside it.
library("E")
twins = about_of(brushes=[{"name": "G", "brush": {**PLAIN, "spacing": s}} for s in (0.2, 0.6)], tips=[])
write(root / "E", "Pens", "G", {"spacing": 0.9})
ops.preferences.brushes_reload()
assert ops.brush.import_file(filepath=str(pack_of("twins", twins)), replace="1") == {"FINISHED"}
assert sorted(round(p["brush"]["spacing"], 3) for p in presets().values()) == [0.2, 0.6], presets().keys()

# Undo with another library in use leaves the tip a brush kept in the first one draws with.
f = library("F")
assert ops.brush.import_file(filepath=str(pack_of("tip", about_of(), {"t.png": png(5)}))) == {"FINISHED"}
tip = presets()["X"]["brush"]["name"]
write(f, "Kept", "Own", {"name": tip, "spacing": 0.77})
library("G")
assert ops.brush.import_undo() == {"FINISHED"}
library("F")
assert "X" not in presets() and not presets()["Own"]["shape_missing"], presets().keys()

# --- No room left on the disk ----------------------------------------------------------------------------------------
class NoRoom:
    """Files can't grow past `size` bytes, as on a full disk."""

    def __init__(self, size):
        self.size = size

    def __enter__(self):
        import resource
        import signal
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (self.size, resource.getrlimit(resource.RLIMIT_FSIZE)[1]))

    def __exit__(self, *_):
        import resource
        resource.setrlimit(resource.RLIMIT_FSIZE, (resource.getrlimit(resource.RLIMIT_FSIZE)[1],) * 2)


if sys.platform != "win32":
    # An import that would replace two brushes and brings a tip and a paper: whichever file there's no room for, the library
    # is as it was, to the byte, with nothing half-written beside. (The first replaced is longer than any file may then
    # grow: there'd be no room to write it back either.)
    noise = lambda n: png(n)[:-12] + b"".join(
        struct.pack(">I", len(d)) + k + d + struct.pack(">I", zlib.crc32(k + d))
        for k, d in ((b"teXt", b"Comment\0" + b"x" * 40000), (b"IEND", b"")))
    brushes = [{"name": "First", "brush": {**PLAIN, "spacing": 0.2}},
               {"name": "Second", "brush": {**PLAIN, "name": "Big", "grainName": "Rough", "spacing": 0.2}}]
    papers = [{"name": "Rough", "file": "p.png"}]
    f = library("Full")
    write(f, "Mine", "First", {"spacing": 0.7}, note="x" * 60000)
    write(f, "Mine", "Second", {"spacing": 0.8}, note="x" * 60000)
    ops.preferences.brushes_reload()
    before = tree(f)
    for at, (tip, paper, limit) in enumerate(((png(21), png(22), 1000), (noise(23), png(24), 20000), (png(25), noise(26), 20000))):
        full = pack_of("full%d" % at, about_of(brushes=brushes, tips=[{"name": "Big", "files": ["t.png"]}], papers=papers),
                       {"t.png": tip, "p.png": paper})
        with NoRoom(limit):
            assert ops.brush.import_file(filepath=str(full), replace="1") == {"CANCELLED"}, at
        ops.preferences.brushes_reload()
        assert tree(f) == before, (at, {k: len(v) for k, v in tree(f).items()})
        assert {n: round(p["brush"]["spacing"], 2) for n, p in presets().items()} == {"First": 0.7, "Second": 0.8}, at
    # With room it goes in, and out again: both as they were.
    assert ops.brush.import_file(filepath=str(full), replace="1") == {"FINISHED"}
    assert {n: round(p["brush"]["spacing"], 2) for n, p in presets().items()} == {"First": 0.2, "Second": 0.2}
    with NoRoom(1000):
        ops.brush.import_undo()
    ops.preferences.brushes_reload()
    assert set(presets()) == {"First", "Second"}, "whole, whichever they are"
    assert not [n for n in tree(f) if n.endswith("@")], list(tree(f))

print("test_brush_packs: PASS")
