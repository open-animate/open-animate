"""Replacing a brush with the current one, and deleting it: the right-click menus of the Draw tool's shelf and the
Brush Settings window's Brushes tab (brush.preset_replace, brush.preset_remove, draw.preset_save replace=1).

The menus themselves need the window: checked live on a private copy.

Run with:  OpenAnimate --background --python tests/test_brush_replace.py
"""

import json
import pathlib
import tempfile

import oanim

wm = oanim.wm
ops = oanim.ops


def close(a, b, tolerance=1e-5):
    return abs(a - b) < tolerance


def library_list():
    return oanim.assets.brush_presets(True)


def library_presets():
    return {p["name"]: p for p in library_list()}


def file_presets():
    return {p["name"]: p for p in oanim.assets.brush_presets(False)}


def pens():
    return {p["name"]: p for p in wm.draw_presets()}


def brush_files():
    return sorted(str(p.relative_to(library / "Brushes")).replace("\\", "/") for p in (library / "Brushes").rglob("*.oabrush"))


def tool_spacing(value):
    assert ops.brush.setting_set(setting="spacing", value=str(value), target="TOOL") == {"FINISHED"}


root = pathlib.Path(tempfile.mkdtemp(prefix="oanim_replace_"))
library = root / "Library"
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}
assert ops.preferences.brushes_reload() == {"FINISHED"}
app_pencil = library_presets()["Pencil"]["brush"]
assert app_pencil["drawSize"] > 0.0, "the app's Pencil has a size of its own"

# --- An app brush: the library gets one of its name, which wins over it --------------------------------------------
assert ops.brush.preset_load(preset="Pencil", library="1", target="TOOL") == {"FINISHED"}
assert wm.draw_settings()["preset"] == "Pencil"
tool_spacing(0.37)
wm.set_draw(line_width=0.05)
assert ops.brush.preset_replace(preset="Pencil", library="1", target="TOOL") == {"FINISHED"}
assert brush_files() == ["Pens/Pencil.oabrush"], brush_files()
saved = json.loads((library / "Brushes" / "Pens" / "Pencil.oabrush").read_text())
assert saved["name"] == "Pencil" and close(saved["brush"]["spacing"], 0.37)
assert close(saved["brush"]["drawSize"], 0.05), "a brush with a size of its own takes the width it draws at now"
names = [p["name"] for p in library_list()]
assert names.count("Pencil") == 1 and "Pencil.001" not in names, names
pencil = library_presets()["Pencil"]
assert close(pencil["brush"]["spacing"], 0.37)
assert pens()["Pencil"]["category"] == "Pens" and close(pens()["Pencil"]["line_width"], 0.05), "still under Pens"
assert wm.draw_settings()["preset"] == "Pencil"

# Again, from another pen: the same file, written over, and the brush is now the one it was saved as.
assert ops.draw.preset_load(name="Ink") == {"FINISHED"}
tool_spacing(0.5)
assert ops.brush.preset_replace(preset="Pencil", library="1", target="TOOL") == {"FINISHED"}
assert wm.draw_settings()["preset"] == "Pencil", wm.draw_settings()["preset"]
assert brush_files() == ["Pens/Pencil.oabrush"]
assert close(library_presets()["Pencil"]["brush"]["spacing"], 0.5)

# Deleting the library's brings the app's back; the app's own can't be deleted.
assert ops.brush.preset_remove(preset="Pencil", library="1") == {"CANCELLED"}
assert brush_files() == []
assert library_presets()["Pencil"]["brush"] == app_pencil, "the app's Pencil shows again"
assert ops.brush.preset_remove(preset="Pencil", library="1") == {"CANCELLED"}
assert "Pencil" in library_presets(), "the app's own brush stays"

# Hard Round (the Basic built-ins) gives way the same way, with no second Hard Round.
assert ops.brush.preset_load(preset="Hard Round", library="1", target="TOOL") == {"FINISHED"}
tool_spacing(0.21)
assert ops.brush.preset_replace(preset="Hard Round", library="1", target="TOOL") == {"FINISHED"}
assert brush_files() == ["Basic/Hard Round.oabrush"]
names = [p["name"] for p in library_list()]
assert names.count("Hard Round") == 1, names
assert close(library_presets()["Hard Round"]["brush"]["spacing"], 0.21)
assert ops.brush.preset_remove(preset="Hard Round", library="1") == {"CANCELLED"}
assert close(library_presets()["Hard Round"]["brush"]["spacing"], 0.1), "the built-in Hard Round is back"

# --- A library brush of the user's: its own file, its name kept -------------------------------------------------
tool_spacing(0.3)
assert ops.brush.preset_add(name="Mine", library="1", category="Stuff", target="TOOL") == {"FINISHED"}
assert close(library_presets()["Mine"]["brush"]["drawSize"], wm.draw_settings()["line_width"]), "it keeps the size it draws at"
tool_spacing(0.66)
wm.set_draw(line_width=0.08)
assert ops.brush.preset_replace(preset="Mine", library="1", target="TOOL") == {"FINISHED"}
assert brush_files() == ["Stuff/Mine.oabrush"], brush_files()
mine = library_presets()["Mine"]["brush"]
assert close(mine["spacing"], 0.66) and close(mine["drawSize"], 0.08), "the width it draws at now"

# A file named otherwise than its brush (renamed by hand) is the one written over.
(library / "Brushes" / "Stuff" / "odd_file.oabrush").write_text(json.dumps({"version": 1, "name": "Odd", "brush": {"spacing": 0.9}}))
assert ops.preferences.brushes_reload() == {"FINISHED"}
assert ops.brush.preset_replace(preset="Odd", library="1", target="TOOL") == {"FINISHED"}
assert brush_files() == ["Stuff/Mine.oabrush", "Stuff/odd_file.oabrush"], brush_files()
assert close(json.loads((library / "Brushes" / "Stuff" / "odd_file.oabrush").read_text())["brush"]["spacing"], 0.66)
assert close(library_presets()["Odd"]["brush"]["spacing"], 0.66)
assert ops.brush.preset_remove(preset="Odd", library="1") == {"CANCELLED"}
assert brush_files() == ["Stuff/Mine.oabrush"] and "Odd" not in library_presets()

assert ops.brush.preset_replace(preset="No Such Brush", library="1", target="TOOL") == {"CANCELLED"}

# --- A project preset: undoable --------------------------------------------------------------------------------------
tool_spacing(0.25)
assert ops.brush.preset_add(name="Proj", target="TOOL") == {"FINISHED"}
tool_spacing(0.75)
assert ops.brush.preset_replace(preset="Proj", library="0", target="TOOL") == {"FINISHED"}
assert sorted(file_presets()) == ["Proj"] and close(file_presets()["Proj"]["brush"]["spacing"], 0.75)
ops.ed.undo()
assert close(file_presets()["Proj"]["brush"]["spacing"], 0.25), "replacing a project preset is undoable"
ops.ed.redo()
assert close(file_presets()["Proj"]["brush"]["spacing"], 0.75)
assert ops.brush.preset_replace(preset="Nope", library="0", target="TOOL") == {"CANCELLED"}

# From the selected shape's brush.
layer = oanim.data.layers.active
layer.add_curve([(-0.5, 0.0), (0.5, 0.0)])
ops.mesh.select_none()
layer.select_points([0])
assert ops.brush.preset_load(preset="Hard Round", library="1") == {"FINISHED"}
assert layer.shape_brush(0)["preset"] == "Hard Round"
assert ops.brush.setting_set(setting="spacing", value="0.44") == {"FINISHED"}
layer.set_shape_style(0, line_width=0.037)
assert ops.brush.preset_replace(preset="Proj", library="0") == {"FINISHED"}
assert close(file_presets()["Proj"]["brush"]["spacing"], 0.44)
assert close(file_presets()["Proj"]["brush"]["drawSize"], 0.037), "it draws at the shape's width"
assert layer.shape_brush(0)["preset"] == "Proj", "the shape's brush is now that preset's"
ops.mesh.select_none()
assert ops.brush.preset_replace(preset="Proj", library="0") == {"CANCELLED"}, "no shape selected"

# --- A saved pen (Mine) --------------------------------------------------------------------------------------------
assert ops.draw.preset_load(name="Ink") == {"FINISHED"}
wm.set_draw(line_width=0.04)
assert ops.draw.preset_save(name="My Pen") == {"FINISHED"}
wm.set_draw(line_width=0.09)
assert ops.draw.preset_save(name="My Pen", replace="1") == {"FINISHED"}
mine_pens = [name for name in pens() if name.startswith("My Pen")]
assert mine_pens == ["My Pen"], mine_pens
assert close(pens()["My Pen"]["line_width"], 0.09) and pens()["My Pen"]["category"] == "Mine"
assert wm.draw_settings()["preset"] == "My Pen"
assert ops.draw.preset_save(name="Ink", replace="1") == {"CANCELLED"}, "a pen that comes with the app"
assert ops.draw.preset_save(name="No Such Pen", replace="1") == {"CANCELLED"}
assert "Ink" in pens() and "Ink.001" not in pens()

print("test_brush_replace: OK")
