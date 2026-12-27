"""The Draw tool's brush panel (the brush button's popover): what its right-click menu's Duplicate, its New group and
its group and brush drags do (brush.preset_duplicate, brush.group_add, brush.group_move, brush.preset_move), and Add
Brush into a group: the project's groups (saved with the file) and the library's.

The panel itself needs the window: checked live on a private copy.

Run with:  OpenAnimate --background --python tests/test_brush_panel.py
"""

import json
import pathlib
import tempfile
import zipfile

import oanim

wm = oanim.wm
ops = oanim.ops
assets = oanim.assets


def file_names():
    return [p["name"] for p in assets.brush_presets(False)]


def file_presets():
    return {p["name"]: p for p in assets.brush_presets(False)}


def library_presets():
    return {p["name"]: p for p in assets.brush_presets(True)}


def brush_files():
    return sorted(str(p.relative_to(library / "Brushes")).replace("\\", "/") for p in (library / "Brushes").rglob("*.oabrush"))


root = pathlib.Path(tempfile.mkdtemp(prefix="oanim_panel_"))
library = root / "Library"
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}
assert ops.preferences.brushes_reload() == {"FINISHED"}

# --- A project without brushes: the panel's Brushes stays when the first group is made ------------------------------
assert assets.brush_project_groups() == [], assets.brush_project_groups()
assert ops.brush.group_add(name="First") == {"FINISHED"}
assert assets.brush_project_groups() == ["Brushes", "First"], assets.brush_project_groups()
ops.ed.undo()
assert assets.brush_project_groups() == []

# --- Duplicate in this file: beside the original, the whole preset, one undo step ------------------------------------
assert ops.brush.preset_load(preset="Graphite Pencil", library="1", target="TOOL") == {"FINISHED"}
assert ops.brush.setting_set(setting="spacing", value="0.37", target="TOOL") == {"FINISHED"}
assert ops.brush.preset_add(name="Sketchy", target="TOOL") == {"FINISHED"}
assert ops.brush.preset_add(name="Last", target="TOOL") == {"FINISHED"}
assert file_names() == ["Sketchy", "Last"], file_names()
assert ops.brush.preset_duplicate(preset="Sketchy", library="0") == {"FINISHED"}
assert file_names() == ["Sketchy", "Sketchy.001", "Last"], "the copy goes beside the original: %s" % file_names()
presets = file_presets()
assert presets["Sketchy.001"]["brush"] == presets["Sketchy"]["brush"], "a copy has the original's settings"
assert presets["Sketchy.001"]["shape_images"] == presets["Sketchy"]["shape_images"] > 0, \
    "a copy carries the original's shape images"
assert ops.brush.preset_duplicate(preset="Sketchy", library="0") == {"FINISHED"}
assert file_names() == ["Sketchy", "Sketchy.002", "Sketchy.001", "Last"], file_names()
ops.ed.undo()
assert file_names() == ["Sketchy", "Sketchy.001", "Last"], "Duplicate is one undo step: %s" % file_names()
assert ops.brush.preset_duplicate(preset="Nothing", library="0") == {"CANCELLED"}
assert wm.banner_report()[1] == "ERROR"

# --- Duplicate in the library: into the original's group, an app brush too -------------------------------------------
assert ops.brush.preset_duplicate(preset="Pencil", library="1") == {"CANCELLED"}, "nothing in the file changed"
assert brush_files() == ["Pens/Pencil.001.oabrush"], brush_files()
copy = library_presets()["Pencil.001"]
assert copy["brush"]["spacing"] == library_presets()["Pencil"]["brush"]["spacing"], "the app's Pencil, not the tool's"
assert ops.brush.preset_duplicate(preset="Pencil.001", library="1") == {"CANCELLED"}
assert brush_files() == ["Pens/Pencil.001.oabrush", "Pens/Pencil.002.oabrush"], brush_files()
assert ops.brush.preset_duplicate(preset="Nothing", library="1") == {"CANCELLED"}
assert wm.banner_report()[1] == "ERROR"

# --- The project's groups: presets made without one go into Brushes ----------------------------------------------------
assert assets.brush_project_groups() == ["Brushes"], assets.brush_project_groups()
assert {p["group"] for p in assets.brush_presets(False)} == {"Brushes"}, "every project preset has a group"

# --- New group in the project: listed, one undo step; no name or a taken one refused --------------------------------
assert ops.brush.group_add(name="  Inks. ") == {"FINISHED"}
assert assets.brush_project_groups() == ["Brushes", "Inks"], "the name is trimmed: %s" % assets.brush_project_groups()
assert not (library / "Brushes" / "Inks").exists(), "a project group is no library folder"
ops.ed.undo()
assert assets.brush_project_groups() == ["Brushes"], "New group is one undo step"
ops.ed.redo()
assert assets.brush_project_groups() == ["Brushes", "Inks"]
before = wm.banner_report()[0]
assert ops.brush.group_add(name="Inks") == {"CANCELLED"}
assert wm.banner_report()[0] > before and wm.banner_report()[1] == "ERROR", "a taken name is refused"
assert ops.brush.group_add(name="   ") == {"CANCELLED"}

# --- Add Brush into a project group ---------------------------------------------------------------------------------
assert ops.brush.preset_add(name="Inky", category="Inks", target="TOOL") == {"FINISHED"}
assert file_presets()["Inky"]["group"] == "Inks", file_presets()["Inky"]
assert ops.brush.preset_add(name="Wet", category="Wash", target="TOOL") == {"FINISHED"}
assert assets.brush_project_groups() == ["Brushes", "Inks", "Wash"], "a new group named in Add Brush is listed"

# --- Dragging a project group: brush.group_move, one undo step ------------------------------------------------------
assert ops.brush.group_move(name="Wash", index="0") == {"FINISHED"}
assert assets.brush_project_groups() == ["Wash", "Brushes", "Inks"], assets.brush_project_groups()
assert ops.brush.group_move(name="Wash", index="9") == {"FINISHED"}, "past the end is the end"
assert assets.brush_project_groups() == ["Brushes", "Inks", "Wash"], assets.brush_project_groups()
assert ops.brush.group_move(name="Inks", index="0") == {"FINISHED"}
ops.ed.undo()
assert assets.brush_project_groups() == ["Brushes", "Inks", "Wash"], "a move is one undo step"
assert ops.brush.group_move(name="Nothing", index="0") == {"CANCELLED"}
assert ops.brush.group_move(name="Inks") == {"CANCELLED"}, "no place given"
assert ops.brush.group_move(name="Inks", index="2") == {"FINISHED"}
assert assets.brush_project_groups() == ["Brushes", "Wash", "Inks"], assets.brush_project_groups()

# --- Dragging a project brush: brush.preset_move, among its group's brushes, one undo step --------------------------
def group_names(group):
    return [p["name"] for p in assets.brush_presets(False) if p["group"] == group]


before_all = file_names()
assert group_names("Brushes") == ["Sketchy", "Sketchy.001", "Last"], group_names("Brushes")
assert ops.brush.preset_move(preset="Last", index="0") == {"FINISHED"}
assert group_names("Brushes") == ["Last", "Sketchy", "Sketchy.001"], group_names("Brushes")
assert sorted(file_names()) == sorted(before_all), "nothing else changes"
assert [n for n in file_names() if n not in group_names("Brushes")] ==     [n for n in before_all if n not in group_names("Brushes")], "the other groups' brushes keep their places"
ops.ed.undo()
assert group_names("Brushes") == ["Sketchy", "Sketchy.001", "Last"], "a brush's move is one undo step"
assert ops.brush.preset_move(preset="Sketchy", index="9") == {"FINISHED"}, "past the end is the end"
assert group_names("Brushes") == ["Sketchy.001", "Last", "Sketchy"], group_names("Brushes")
assert ops.brush.preset_move(preset="Nothing", index="0") == {"CANCELLED"}
assert ops.brush.preset_move(preset="Last") == {"CANCELLED"}, "no place given"

# --- Saved with the file, in order; an older file's presets go into Brushes -----------------------------------------
saved = root / "groups.oanim"
assert ops.wm.save_as_mainfile(filepath=str(saved)) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=str(saved)) == {"FINISHED"}
assert assets.brush_project_groups() == ["Brushes", "Wash", "Inks"], assets.brush_project_groups()
assert file_presets()["Inky"]["group"] == "Inks" and file_presets()["Wet"]["group"] == "Wash"
older = root / "older.oanim"
with zipfile.ZipFile(saved) as src, zipfile.ZipFile(older, "w", zipfile.ZIP_DEFLATED) as dst:
    for item in src.infolist():
        data = src.read(item.filename)
        if item.filename == "document.json":
            doc = json.loads(data)
            found = []

            def older_presets(node):
                """Wherever the presets are kept: without groups, as before."""
                if isinstance(node, dict):
                    if "brush_presets" in node:
                        node.pop("brush_groups", None)
                        for p in node["brush_presets"]:
                            p.pop("group", None)
                        found.append(node)
                    for v in node.values():
                        older_presets(v)
                elif isinstance(node, list):
                    for v in node:
                        older_presets(v)

            older_presets(doc)
            assert found, "the file keeps its presets somewhere"
            data = json.dumps(doc).encode()
        dst.writestr(item, data)
assert ops.wm.open_mainfile(filepath=str(older)) == {"FINISHED"}
assert assets.brush_project_groups() == ["Brushes"], assets.brush_project_groups()
assert {p["group"] for p in assets.brush_presets(False)} == {"Brushes"}
assert ops.wm.open_mainfile(filepath=str(saved)) == {"FINISHED"}

# --- New group in the library: an empty folder, listed; no name or a taken one refused ------------------------------
assert ops.brush.group_add(name="  Studies. ", library="1") == {"CANCELLED"}, "nothing in the file changed"
assert (library / "Brushes" / "Studies").is_dir(), "the name is trimmed for the folder"
assert "Studies" in assets.brush_categories(), assets.brush_categories()
assert "Studies" not in assets.brush_project_groups()
before = wm.banner_report()[0]
assert ops.brush.group_add(name="Studies", library="1") == {"CANCELLED"}
assert wm.banner_report()[0] > before and wm.banner_report()[1] == "ERROR", "a taken name is refused"
assert ops.brush.group_add(name="Pens", library="1") == {"CANCELLED"}, "the app's groups are taken too"
assert wm.banner_report()[1] == "ERROR"

# --- Add Brush into the new library group ---------------------------------------------------------------------------
assert ops.brush.preset_add(name="Sketchy", library="1", category="Studies", target="TOOL") == {"FINISHED"}
assert "Studies/Sketchy.oabrush" in brush_files(), brush_files()
assert library_presets()["Sketchy"]["group"] == "Studies"

# --- Dragging a library group: kept in Brushes/groups.json, by name after the moved ones ----------------------------
cats = assets.brush_categories()
assert cats == sorted(cats), "by name until dragged: %s" % cats
assert ops.brush.group_move(name="Studies", index="0", library="1") == {"CANCELLED"}, "nothing in the file changed"
assert assets.brush_categories() == ["Studies"] + [c for c in cats if c != "Studies"], assets.brush_categories()
assert json.loads((library / "Brushes" / "groups.json").read_text())["order"][0] == "Studies"
assert ops.brush.group_add(name="Aardvark", library="1") == {"CANCELLED"}
assert assets.brush_categories()[0] == "Studies", "the order holds when a group is added"
assert "Aardvark" in assets.brush_categories()
last = assets.brush_categories()[-1]
assert ops.brush.group_move(name=last, index="0", library="1") == {"CANCELLED"}
assert assets.brush_categories()[:2] == [last, "Studies"], assets.brush_categories()
before = wm.banner_report()[0]
assert ops.brush.group_move(name="Nothing", index="0", library="1") == {"CANCELLED"}
assert wm.banner_report()[0] > before and wm.banner_report()[1] == "ERROR"

# --- Dragging a library brush: kept in groups.json, as is the groups' order --------------------------------------------
pens = [p["name"] for p in assets.brush_presets(True) if p["group"] == "Pens"]
assert len(pens) >= 3, pens
assert ops.brush.preset_move(preset=pens[-1], index="0", library="1") == {"CANCELLED"}, "nothing in the file changed"
moved = [p["name"] for p in assets.brush_presets(True) if p["group"] == "Pens"]
assert moved == [pens[-1]] + pens[:-1], moved
saved = json.loads((library / "Brushes" / "groups.json").read_text())
assert saved["brushes"]["Pens"][0] == pens[-1] and saved["order"][0] == last, "both orders kept: %s" % saved
assert ops.preferences.brushes_reload() == {"FINISHED"}
assert [p["name"] for p in assets.brush_presets(True) if p["group"] == "Pens"] == moved, "the order holds on reload"
assert ops.brush.preset_add(name="Newest", library="1", category="Pens", target="TOOL") == {"FINISHED"}
after = [p["name"] for p in assets.brush_presets(True) if p["group"] == "Pens"]
assert after[:len(moved)] == moved and after[-1] == "Newest", "a new brush goes after the moved ones: %s" % after
before = wm.banner_report()[0]
assert ops.brush.preset_move(preset="Nothing", index="0", library="1") == {"CANCELLED"}
assert wm.banner_report()[0] > before and wm.banner_report()[1] == "ERROR"

print("brush panel: ok")
