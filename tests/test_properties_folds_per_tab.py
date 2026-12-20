"""Properties' tabs open and fold their panels on their own: a panel of one name on two tabs (Actions on Bone and
Armature, Selected Points on Points and others) folds apart. A file's older folds, kept by the panel's name alone, are
where each tab starts, until it is clicked there.

Run with:  OpenAnimate --background --python tests/test_properties_folds_per_tab.py
"""

import os
import tempfile

import oanim

wm, ops = oanim.wm, oanim.ops

# --- Folding a card on one tab leaves another tab's of the same name open (Bones, open by default)
assert wm.properties_panel_open("Layer", "Bones") and wm.properties_panel_open("Armature", "Bones")
wm.properties_panel_click("Layer", "Bones", False)
assert not wm.properties_panel_open("Layer", "Bones")
assert wm.properties_panel_open("Armature", "Bones"), "the Armature tab's Bones stays open"
assert wm.ui_open() == {"Properties/Layer/Bones": False}, wm.ui_open()
wm.properties_panel_click("Layer", "Bones", True)
assert wm.ui_open() == {}, ("back to its default, nothing kept", wm.ui_open())

# --- Selected Points the same, a panel closed by default too
wm.properties_panel_click("Points", "Selected Points", False)
assert wm.properties_panel_open("Layer", "Selected Points")
wm.properties_panel_click("Layer", "Bevel", True, default_open=False)
assert not wm.properties_panel_open("Points", "Bevel", default_open=False)

# --- An older file's fold by name alone: every tab starts from it, then each keeps its own
ops.wm.read_homefile(confirmed="1")
wm.set_ui_open("Properties/Bones", False)
assert not wm.properties_panel_open("Layer", "Bones") and not wm.properties_panel_open("Armature", "Bones")
wm.properties_panel_click("Armature", "Bones", True)  # opened there: back to the default, but kept
assert wm.properties_panel_open("Armature", "Bones"), "opened, the old fold doesn't close it again"
assert not wm.properties_panel_open("Layer", "Bones"), "the Layer tab still as the file left it"
assert wm.ui_open()["Properties/Armature/Bones"] is True, wm.ui_open()
wm.properties_panel_click("Layer", "Bones", False)  # already folded: nothing new kept
assert "Properties/Layer/Bones" not in wm.ui_open(), wm.ui_open()

# --- Saved and opened again
p = os.path.join(tempfile.mkdtemp(), "folds.oanim")
assert ops.wm.save_as_mainfile(filepath=p) == {'FINISHED'}
assert ops.wm.open_mainfile(filepath=p, confirmed="1") == {'FINISHED'}
assert wm.properties_panel_open("Armature", "Bones") and not wm.properties_panel_open("Layer", "Bones")

print("properties folds per tab: ok")
