"""The workspaces are saved in the file: which areas, which editor each is, how they lie and how each is set. A file
from before has none; a hand-made one opens with what of it makes sense.

Run with:  OpenAnimate --background --python tests/test_workspaces.py
"""

import json
import os
import tempfile
import zipfile

import oanim

wm = oanim.wm
ops = oanim.ops
folder = tempfile.mkdtemp(prefix="oanim_workspaces_")
plain = os.path.join(folder, "plain.oanim")


def document(path):
    with zipfile.ZipFile(path) as z:
        return json.loads(z.read("document.json"))


def written(name, workspaces):
    data = document(plain)
    data["document"]["workspaces"] = workspaces
    path = os.path.join(folder, name + ".oanim")
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("document.json", json.dumps(data))
    return path


def opened(name, workspaces):
    assert ops.wm.open_mainfile(filepath=written(name, workspaces), confirmed="1") == {'FINISHED'}
    return wm.workspaces()


# A file from before: none, and none written.
assert ops.wm.save_as_mainfile(filepath=plain) == {'FINISHED'}
assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
assert "workspaces" not in document(plain)["document"]
assert wm.workspaces()["list"] == []

# The Asset Shelf turned into a viewport of its own look, the viewport split, one area floating.
overlays = dict(wm.overlays(), raster_mask_color=[1.0, 0.0, 0.0])
small = dict(overlays, grid=True, show=False, handles="ALL")
mine = {
    "active": 1, "viewport": 7, "list": [
        {"name": "Layout", "kind": "LAYOUT", "areas": [
            {"id": 1, "type": "VIEWPORT", "center": [1.5, -2.0], "zoom": 300.0, "shading": "RENDERED",
             "shading_last": "WIREFRAME", "overlays": overlays},
            {"id": 2, "type": "LAYERS", "draw_order_view": True, "only_shown_switch": True,
             "switch_all": [41, 7], "restrict": 5},
            {"id": 3, "type": "PROPERTIES", "tab": 10},
            {"id": 4, "type": "TIMELINE", "frames": [-5.0, 60.0], "names_width": 210.0},
            {"id": 5, "type": "VIEWPORT", "center": [0.0, 0.0], "zoom": 80.0, "shading": "WIREFRAME",
             "shading_last": "SOLID", "overlays": small},
            {"id": 6, "type": "ASSET_SHELF", "section": 2, "tab": 1, "tile": 96.0, "preview": False,
             "names": False, "folded": [12, 34], "pins": [34, 12, 56], "pose_pins": [0, 7],
             "pose_folded": [7, 0]},
            {"id": 8, "type": "TEXT_EDITOR", "line_numbers": False}],
         "layout": {"split": "Y", "ratio": 0.75, "parts": [
             {"split": "X", "ratio": 0.8, "parts": [
                 {"areas": [1], "central": True}, {"split": "Y", "ratio": 0.4, "parts": [{"areas": [2]}, {"areas": [3]}]}]},
             {"split": "X", "ratio": 0.6, "parts": [{"areas": [4]}, {"areas": [8, 5]}]}]},
         "floating": [{"position": [200.0, 150.0], "size": [400.0, 300.0], "layout": {"areas": [6]}}]},
        {"name": "Mine", "kind": "ANIMATION", "areas": [
            {"id": 7, "type": "VIEWPORT", "center": [0.0, 0.0], "zoom": 0.0, "shading": "SOLID",
             "shading_last": "RENDERED", "overlays": overlays}]}]}
got = opened("mine", mine)
assert got == mine, got

# Kept by everything that isn't about them, saved as they were.
ops.layer.new()
ops.ed.undo()
assert wm.workspaces() == mine
saved = os.path.join(folder, "saved.oanim")
assert ops.wm.save_as_mainfile(filepath=saved) == {'FINISHED'}
assert document(saved)["document"]["workspaces"] == mine
assert wm.workspaces() == mine
# New: the defaults again; opening brings them back, and a copy saved elsewhere has them.
assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'} and wm.workspaces()["list"] == []
assert ops.wm.open_mainfile(filepath=saved, confirmed="1") == {'FINISHED'} and wm.workspaces() == mine
copy = os.path.join(folder, "copy.oanim")
assert ops.wm.save_copy(filepath=copy) == {'FINISHED'} and document(copy)["document"]["workspaces"] == mine
# One with none isn't given another file's.
assert ops.wm.open_mainfile(filepath=plain, confirmed="1") == {'FINISHED'} and wm.workspaces()["list"] == []

# --- A file made by hand: what makes no sense is left out -------------------------------------------------------------
odd = opened("odd", {
    "active": 3, "viewport": 99, "list": [
        7,
        {"name": "", "areas": []},
        {"name": "A", "kind": "NONE", "areas": [
            {"id": 1, "type": "VIEWPORT", "center": ["x"], "zoom": -4, "shading": "X", "overlays": 5},
            {"id": 1, "type": "LAYERS"}, {"id": 0, "type": "LAYERS"}, {"id": -3, "type": "INFO"},
            {"id": 2, "type": "NOPE"}, "no", {"id": 3, "type": "TIMELINE", "frames": [10, 5], "names_width": 1e30},
            {"id": 4, "type": "ASSET_SHELF", "section": 9, "tab": -2, "tile": 1e9, "folded": [5, "x", -3, 0, 1.5, 5],
             "pins": [9, 3, 9, "y", 0], "pose_pins": 4, "names": "no",
             "pose_folded": [3, "z", 3, -1, 0]},
            {"id": 5, "type": "PROPERTIES", "tab": -1}],
         "layout": {"split": "Q", "ratio": 50, "parts": [
             {"areas": [1, 1, 2, 77, "a", 3], "central": True},
             {"split": "Y", "parts": [{"areas": [1], "central": False}, {"areas": [4], "central": True}]}]},
         "floating": [{"position": [-1e30, 1e30], "size": [0, 1e30], "layout": {"areas": [5]}},
                      {"layout": {"areas": [5]}}, 3, {"layout": 4}]},
        {"name": "B", "kind": "SCRIPTING", "areas": [{"id": 1, "type": "INFO"}, {"id": 9, "type": "INFO"}],
         "layout": {"parts": [1, 2]}},
        {"name": "A", "areas": []}]})
assert [w["name"] for w in odd["list"]] == ["A", "B"] and odd["active"] == 1 and odd["viewport"] == 0
a, b = odd["list"]
assert a["kind"] == "LAYOUT" and b["kind"] == "SCRIPTING"
assert [(x["id"], x["type"]) for x in a["areas"]] == [(1, "VIEWPORT"), (3, "TIMELINE"), (4, "ASSET_SHELF"),
                                                      (5, "PROPERTIES")]
assert [x["id"] for x in b["areas"]] == [9] and "layout" not in b
view, timeline, shelf, props = a["areas"]
assert view["zoom"] == 0 and view["center"] == [0, 0] and view["shading"] == "SOLID" and view["overlays"]["show"]
assert "frames" not in timeline and timeline["names_width"] == 10000
assert (shelf["section"], shelf["tab"], shelf["tile"]) == (2, 0, 160) and props["tab"] == 0
assert shelf["folded"] == [5], ("a folded card: switch ids only, each once", shelf)
assert shelf["pins"] == [9, 3] and "pose_pins" not in shelf, ("pins: ids each once, in their order", shelf)
assert shelf["pose_folded"] == [3, 0], ("pose cards: 0 is Unsorted, kept", shelf)
assert "names" not in shelf, ("a name setting that isn't true or false: on, the default, not written", shelf)
assert a["layout"] == {"split": "X", "ratio": 0.98, "parts": [{"areas": [1, 3], "central": True}, {"areas": [4]}]}, a
assert a["floating"] == [{"position": [0, 20000], "size": [100, 20000], "layout": {"areas": [5]}}], a["floating"]
for bad in (5, [], {"list": 4}, {"list": []}, {"list": [{"name": "A"}]}):
    assert opened("bad", bad)["list"] == [], bad
deep = {"areas": [1]}
for _ in range(300):
    deep = {"split": "X", "ratio": 0.5, "parts": [deep, {"areas": [2]}]}
deep = opened("deep", {"list": [{"name": "A", "areas": [{"id": 1, "type": "INFO"}, {"id": 2, "type": "INFO"}],
                                 "layout": deep}]})
assert deep["list"][0]["layout"] == {"areas": [2]}, deep

# Each viewport's Local View: written for each, the last used one's as / left it; read back into the one last used,
# the others' kept for their areas; what isn't a layer id left out; a new file shows every layer.
ops.wm.read_homefile(confirmed="1")
assert ops.layer.new() == {'FINISHED'}
ids = {l.name: l.id for l in oanim.data.layers.all()}
picked = oanim.data.layers.active
assert ops.wm.save_as_mainfile(filepath=plain) == {'FINISHED'}
other = [i for n, i in ids.items() if n != picked.name][0]
local = opened("local", {"active": 0, "viewport": 1, "list": [{"name": "Layout", "kind": "LAYOUT", "areas": [
    {"id": 1, "type": "VIEWPORT", "local_view": [picked.id, "x", -3, 0, 1.5]},
    {"id": 2, "type": "VIEWPORT", "local_view": [other]},
    {"id": 3, "type": "VIEWPORT"}]}]})
areas = local["list"][0]["areas"]
assert areas[0]["local_view"] == [picked.id] and areas[1]["local_view"] == [other], areas
assert "local_view" not in areas[2], "none: every layer shown, nothing written"
assert wm.local_view() == [picked.name], "the viewport last used shows its own"
assert ops.view.local_view() == {'FINISHED'} and wm.local_view() == []
saved = os.path.join(folder, "local_saved.oanim")
assert ops.wm.save_as_mainfile(filepath=saved) == {'FINISHED'}
areas = document(saved)["document"]["workspaces"]["list"][0]["areas"]
assert "local_view" not in areas[0] and areas[1]["local_view"] == [other], "/ there: written as it is now"
assert ops.view.local_view() == {'FINISHED'} and wm.local_view() == [picked.name]
assert ops.wm.save_mainfile() == {'FINISHED'}
assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'} and wm.local_view() == [], "a new file: every layer"
# (A layer made there gets the ids the last file's had: a Local View kept from it would show it alone.)
assert ops.layer.new() == {'FINISHED'} and picked.id in [l.id for l in oanim.data.layers.all()]
assert wm.local_view() == [], ("a new file's layers all shown", wm.local_view())
assert ops.wm.open_mainfile(filepath=saved, confirmed="1") == {'FINISHED'}
assert wm.local_view() == [picked.name], "opened again: the one last used's back"
assert wm.workspaces()["list"][0]["areas"][1]["local_view"] == [other]

ops.wm.read_homefile(confirmed="1")
print("workspaces: ok")
