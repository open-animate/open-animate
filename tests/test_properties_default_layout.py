"""Properties' cards start as the built-in layout has them (editors/panel_defaults.cc):
which are folded and each tab's order, where a file hasn't said otherwise. A file's own folds and dragged orders win,
a click back to the layout's state keeps nothing, and an older file opens as it was saved.

Run with:  OpenAnimate --background --python tests/test_properties_default_layout.py
"""

import os
import tempfile

import oanim

wm, ops = oanim.wm, oanim.ops
ops.wm.read_homefile(confirmed="1")
assert wm.ui_open() == {}, wm.ui_open()

# --- Folded by the layout on every tab that shows them; the rest open as before
for tab, title in (("Armature", "Actions"), ("Layer", "Transform"), ("Layer", "Raster"),
                   ("Layer", "Bone Group"), ("Bone", "Relations"), ("Bone", "Viewport Display"),
                   ("Points", "Point Weights"), ("Armature", "Collections")):
    assert not wm.properties_panel_open(tab, title), (tab, title)
for tab, title in (("Layer", "Layer"), ("Layer", "Compositing"), ("Armature", "Bones"), ("Bone", "Bone"),
                   ("Bone Actions", "Actions"), ("Bone Actions", "Fix Actions"), ("Bone Actions", "Spots"),
                   ("Document", "Format"), ("Shape", "Fill")):
    assert wm.properties_panel_open(tab, title), (tab, title)
# A card the layout leaves out keeps the default its panel asks for
assert not wm.properties_panel_open("Layer", "Bevel", default_open=False)

# --- Opened, it is kept; folded again, the layout's state, nothing kept
wm.properties_panel_click("Bone", "Relations", True)
assert wm.properties_panel_open("Bone", "Relations")
assert wm.ui_open() == {"Properties/Bone/Relations": True}, wm.ui_open()
wm.properties_panel_click("Bone", "Relations", False)
assert wm.ui_open() == {}, ("back to the layout's state, nothing kept", wm.ui_open())
# Two tabs with a card of one name: each its own fold, one open by the layout, the other folded
wm.properties_panel_click("Bone Actions", "Actions", False)
assert not wm.properties_panel_open("Bone Actions", "Actions") and not wm.properties_panel_open("Armature", "Actions")
assert wm.ui_open() == {"Properties/Bone Actions/Actions": False}, wm.ui_open()
wm.properties_panel_click("Bone Actions", "Actions", True)
assert wm.ui_open() == {}, ("back to the layout's state, nothing kept", wm.ui_open())
wm.properties_panel_click("Layer", "Compositing", False)
assert wm.ui_open() == {"Properties/Layer/Compositing": False}, wm.ui_open()

# --- Each tab's order: the layout's, until one is dragged
assert wm.properties_panel_order("Bone") == ["Bone", "Bendy Bones", "Relations", "Viewport Display",
                                             "Collections"], wm.properties_panel_order("Bone")
assert wm.properties_panel_order("Layer")[:5] == ["Layer", "Frame by Frame", "Compositing", "Raster", "Transform"]
assert wm.properties_panel_order("Document")[0] == "Document"
assert wm.properties_panel_order("Shape") == []  # no layout for it: as first drawn
wm.set_properties_panel_order("Bone", ["Relations", "Bone"])
assert wm.properties_panel_order("Bone") == ["Relations", "Bone"], "a dragged order wins"
assert wm.properties_panel_order("Layer")[0] == "Layer", "other tabs keep the layout's"

# --- An older file's own folds win; saved and opened again
wm.set_ui_open("Properties/Transform", True)
assert wm.properties_panel_open("Layer", "Transform"), "the file's fold by name wins over the layout"
p = os.path.join(tempfile.mkdtemp(), "layout.oanim")
assert ops.wm.save_as_mainfile(filepath=p) == {'FINISHED'}
assert ops.wm.open_mainfile(filepath=p, confirmed="1") == {'FINISHED'}
assert wm.properties_panel_open("Layer", "Transform") and not wm.properties_panel_open("Layer", "Compositing")
assert not wm.properties_panel_open("Armature", "Actions") and wm.properties_panel_open("Bone Actions", "Actions")
assert wm.properties_panel_order("Bone") == ["Relations", "Bone"]

print("properties default layout: ok")
