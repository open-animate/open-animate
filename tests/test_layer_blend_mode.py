"""A layer's Blend Mode (Layer tab > Compositing): how the layer is laid on what is under it, the usual modes
(Normal to Divide, the brush's blend modes without its paint-only ones). The property and its names, saving and
opening, a duplicate keeping it, and a blended group drawn as one image (what is in it blended together first, as
a faded group is), so a rule on one layer inside moves all of it.

The GPU draws the blend; background runs have no GL. It was checked in a private copy by render_png: Multiply,
Screen, Difference, Add and Multiply at half opacity over a plain colour, and a Multiply group, each exactly the
W3C compositing formula's colour.

Run with:  OpenAnimate --background --python tests/test_layer_blend_mode.py
"""

import os
import tempfile

import oanim

doc = oanim.data.document
layers = oanim.data.layers
ops = oanim.ops

MODES = ["NORMAL", "DARKEN", "MULTIPLY", "COLOR_BURN", "LINEAR_BURN", "SUBTRACT", "DARKER_COLOR", "LIGHTEN",
         "SCREEN", "COLOR_DODGE", "GLOW_DODGE", "ADD", "ADD_GLOW", "LIGHTER_COLOR", "OVERLAY", "SOFT_LIGHT",
         "HARD_LIGHT", "VIVID_LIGHT", "LINEAR_LIGHT", "PIN_LIGHT", "HARD_MIX", "DIFFERENCE", "EXCLUSION", "HUE",
         "SATURATION", "COLOR", "BRIGHTNESS", "DIVIDE"]


def find(name):
    found = []

    def walk(ls):
        for l in ls:
            if l.name == name:
                found.append(l)
            walk(l.children)

    walk(list(layers))
    return found[0]


def new_layer(name, group=None):
    ops.layer.new()
    l = layers.active
    l.name = name
    l.add_curve([(0.0, 0.0), (1.0, 0.0), (1.0, 1.0), (0.0, 1.0)], closed=True, fill=True)
    if group is not None:
        ops.layer.move_to_group(group=str(group.id))
    return l


# --- The property: Normal by default, every mode by name ----------------------------------------------------
base = layers.active
base.name = "Base"
top = new_layer("Top")
assert top.blend_mode == "NORMAL", top.blend_mode
for m in MODES:
    top.blend_mode = m
    assert top.blend_mode == m, (m, top.blend_mode)
try:
    top.blend_mode = "ERASE"  # a brush's paint-only mode, not a layer's
    raise AssertionError("ERASE taken as a layer blend mode")
except (ValueError, TypeError, KeyError, RuntimeError):
    pass
top.blend_mode = "MULTIPLY"

# --- A duplicate keeps it -----------------------------------------------------------------------------------
layers.active = top
assert ops.layer.duplicate() == {'FINISHED'}
copy = layers.active
assert copy.id != top.id and copy.blend_mode == "MULTIPLY", copy.blend_mode
ops.layer.delete()

# --- A blended group is drawn as one image: a rule on a layer inside moves all of it ------------------------
ops.layer.new_group()
arm = layers.active
arm.name = "Arm"
sleeve = new_layer("Sleeve", group=arm)
paw = new_layer("Paw", group=arm)
layers.active = arm
chest = new_layer("Chest")
order = lambda: oanim.data.draw_order
doc.frame_current = 5
layers.active = paw
assert ops.layer.draw_order_set(mode="FRONT", target="Chest") == {'FINISHED'}
o = order()
assert o.index("Paw") > o.index("Chest") > o.index("Sleeve"), o
arm.blend_mode = "SCREEN"
o = order()
assert o.index("Sleeve") > o.index("Chest") and o.index("Paw") > o.index("Chest"), o
arm.blend_mode = "NORMAL"
o = order()
assert o.index("Sleeve") < o.index("Chest") < o.index("Paw"), o
arm.blend_mode = "SCREEN"
doc.frame_current = 0

# --- Saved and opened again; Normal isn't written --------------------------------------------------------------
path = os.path.join(tempfile.gettempdir(), "oa_layer_blend_%d.oanim" % os.getpid())
try:
    assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
    assert ops.wm.open_mainfile(filepath=path) == {'FINISHED'}
    assert find("Top").blend_mode == "MULTIPLY", find("Top").blend_mode
    assert find("Arm").blend_mode == "SCREEN", find("Arm").blend_mode
    assert find("Base").blend_mode == "NORMAL"
    assert find("Chest").blend_mode == "NORMAL"
    import json
    import zipfile
    with zipfile.ZipFile(path) as z:
        text = "".join(z.read(n).decode("utf-8", "replace") for n in z.namelist() if n.endswith(".json"))
    assert text.count('"blend_mode"') == 2, text.count('"blend_mode"')
finally:
    if os.path.exists(path):
        os.remove(path)

print("layer blend mode OK")
