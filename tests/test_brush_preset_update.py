"""The Draw tool header's Size, Opacity and Stabilization kept in the Stroke Pen's brush preset (brush.preset_update,
called as an edit of one of them ends): the project's preset or the asset library's (an app brush getting a library
file of its name), only the field edited, the preset's other settings as they were.

Run with:  OpenAnimate --background --python tests/test_brush_preset_update.py
"""

import pathlib
import tempfile

import oanim

wm, ops = oanim.wm, oanim.ops
root = pathlib.Path(tempfile.mkdtemp(prefix="oanim_preset_update_"))
library = root / "Library"
assert ops.preferences.asset_library_set(directory=str(library)) == {'FINISHED'}


def close(a, b, tolerance=1e-5):
    return abs(a - b) < tolerance


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, setting


def project(name):
    return {p["name"]: p for p in oanim.assets.brush_presets()}[name]["brush"]


def in_library(name):
    return {p["name"]: p for p in oanim.assets.brush_presets(True)}[name]["brush"]


ops.wm.read_homefile(confirmed="1")
ops.layer.new()
oanim.data.document.frame_current = 0
ops.draw.preset_load(name="Ink")

# --- A project preset ------------------------------------------------------------------------------------------------
wm.set_draw(line_width=0.02)
tool("stabilizeWindow", 10)
tool("spacing", 0.07)
assert ops.brush.preset_add(name="Mine", target="TOOL") == {"FINISHED"}
saved = project("Mine")
assert close(saved["drawSize"], 0.02) and saved["stabilizeWindow"] == 10, saved
# The header's Size, changed: only the size goes into the preset.
wm.set_draw(line_width=0.035, stabilize_window=40)
assert ops.brush.preset_update(size="1") == {"FINISHED"}
got = project("Mine")
assert close(got["drawSize"], 0.035), got["drawSize"]
assert got["stabilizeWindow"] == 10, "only the field edited"
# Stabilization, and Opacity.
assert ops.brush.preset_update(stabilize="1") == {"FINISHED"}
assert project("Mine")["stabilizeWindow"] == 40
c = wm.draw_settings()["line_color"]
wm.set_draw(line_color=(c[0], c[1], c[2], 0.6))
assert ops.brush.preset_update(opacity="1") == {"FINISHED"}
got = project("Mine")
assert close(got["drawOpacity"], 0.6), got["drawOpacity"]
assert close(got["spacing"], 0.07), "the preset's other settings as they were"
# A brush change the header didn't make stays out of the preset.
tool("spacing", 0.2)
assert ops.brush.preset_update(size="1") == {"CANCELLED"}, "nothing of the size changed"
assert close(project("Mine")["spacing"], 0.07)
# Undone, the preset's size goes back.
wm.set_draw(line_width=0.05)
assert ops.brush.preset_update(size="1") == {"FINISHED"}
ops.ed.undo()
assert close(project("Mine")["drawSize"], 0.035), project("Mine")["drawSize"]
# Picked again, it draws at what the header kept.
ops.draw.preset_load(name="Ink")
assert ops.brush.preset_load(preset="Mine", target="TOOL") == {"FINISHED"}
s = wm.draw_settings()
assert close(s["line_width"], 0.035) and s["stabilize_window"] == 40 and close(s["line_color"][3], 0.6), s

# --- A shelf pen: the library's (an app brush gets a library file of its name) ---------------------------------------
# (The shelf remembers the brush its Ink pen held this session, Mine: Ink's own brush loaded from the library, as the
# brush button does, puts the pen back as saved.)
assert ops.brush.preset_load(preset="Ink", library="1", target="TOOL") == {"FINISHED"}
assert wm.draw_settings()["preset"] == "Ink"
before = in_library("Ink")
wm.set_draw(line_width=0.031)
assert ops.brush.preset_update(size="1") == {"CANCELLED"}, "the library isn't in the file: no undo step"
got = in_library("Ink")
assert close(got["drawSize"], 0.031), got["drawSize"]
assert got["stabilizeWindow"] == before["stabilizeWindow"] and close(got["spacing"], before["spacing"])
assert list(library.rglob("Ink.oabrush")), "a library file of its name"
# The shelf's pen picked again draws at it.
ops.draw.preset_load(name="Pencil")
ops.draw.preset_load(name="Ink")
assert close(wm.draw_settings()["line_width"], 0.031), wm.draw_settings()["line_width"]
# Loaded from the library's brushes, it's kept there too.
assert ops.brush.preset_load(preset="Pencil", library="1", target="TOOL") == {"FINISHED"}
tool("stabilizeWindow", 33)
assert ops.brush.preset_update(stabilize="1") == {"CANCELLED"}
assert in_library("Pencil")["stabilizeWindow"] == 33

# --- A brush of no preset, or another pen: nothing kept --------------------------------------------------------------
ops.draw.preset_load(name="Ink")
tool("preset", "")
wm.set_draw(line_width=0.06)
assert ops.brush.preset_update(size="1") == {"CANCELLED"}
assert close(in_library("Ink")["drawSize"], 0.031)
ops.draw.preset_load(name="Fill Pen")
assert ops.brush.preset_update(size="1") == {"CANCELLED"}

print("brush_preset_update: OK")
