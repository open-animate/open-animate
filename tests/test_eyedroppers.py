"""Eyedroppers on the Shape card.

The Line and Fill rows' eyedropper takes the pixel under a click, or with Alt the line or fill colour of the shape under
it as stored (alpha too). Its keys show in the status bar with key and mouse icons; the
cue by the cursor says only what a click takes. The row writes the pick, then pushes its undo step ("Eyedropper Fill Color"): the step holds
it, the layer gets a new revision (so the viewport draws it again), and Redo brings the pick back. What Alt takes: the
topmost shape's line where its drawn width is, else its fill; the pixel where a raster layer's paint, a gradient or a
line of more than one colour is on top.

The material row's eyedropper (mesh.style_copy_from what=MATERIAL): the selected shapes are linked to the clicked
shape's material, or take its own look as theirs.

Run with:  OpenAnimate --background --python tests/test_eyedroppers.py
"""

import oanim
from oanim import _oanim

ops = oanim.ops
layers = oanim.data.layers
wm = oanim.wm


def close(a, b, eps=1e-5):
    return all(abs(x - y) < eps for x, y in zip(a, b))


def square(layer, x0, y0=0.0, size=0.4):
    x1, y1 = x0 + size, y0 + size
    layer.add_curve([(x0, y0), (x1, y0), (x1, y1), (x0, y1)], closed=True, fill=True)


def scene():
    """Two squares on one layer, each its own colours; both picked."""
    assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
    oanim.data.document.frame_current = 0
    layer = layers.active
    layer.name = "Ink"
    square(layer, -1.0)
    square(layer, 0.0)
    layer.set_shape_style(0, fill=(0.9, 0.2, 0.1, 1.0), line=(0.1, 0.1, 0.1, 1.0), line_width=0.02)
    layer.set_shape_style(1, fill=(0.2, 0.4, 0.9, 1.0), line=(0.0, 0.5, 0.0, 1.0), line_width=0.02)
    ops.mesh.select_none()
    layer.select_points(list(range(8)))
    return layer


# --- An eyedropper's pick on the Line and Fill row: written, then its step pushed --------------------------------------
layer = scene()
picked = (0.3, 0.7, 0.5, 0.6)
revision = _oanim.layer_revision(layer.id)
steps = len(wm.undo_history()[0])
assert wm.shape_card_edit(layer, 0, "fill_eyedropper", picked)
assert close(layer.shape_style(0)["fill"], picked) and close(layer.shape_style(1)["fill"], picked), "both picked take it"
assert wm.undo_history()[0][-1] == "Eyedropper Fill Color" and len(wm.undo_history()[0]) == steps + 1
# The step marked the layer changed: the viewport doesn't keep its old picture (the bug: it did, till overlays went off
# and on, the step having been pushed before the colour was written).
assert _oanim.layer_revision(layer.id) != revision, "the layer drawn again after the pick"
ops.ed.undo()
assert close(layer.shape_style(0)["fill"], (0.9, 0.2, 0.1, 1.0)) and close(layer.shape_style(1)["fill"], (0.2, 0.4, 0.9, 1.0))
ops.ed.redo()
assert close(layer.shape_style(0)["fill"], picked) and close(layer.shape_style(1)["fill"], picked), "Redo has the pick"
# The line row the same way, its own step.
assert wm.shape_card_edit(layer, 1, "line_eyedropper", (1.0, 1.0, 0.0, 1.0))
assert wm.undo_history()[0][-1] == "Eyedropper Line Color"
assert close(layer.shape_style(0)["line"], (1, 1, 0, 1)), "the other picked shape takes the line too"

# The colour the shape shown has already, given again: the other takes it all the same, in one step.
layer = scene()
steps = len(wm.undo_history()[0])
assert wm.shape_card_edit(layer, 0, "fill_eyedropper", (0.9, 0.2, 0.1, 1.0))
assert close(layer.shape_style(1)["fill"], (0.9, 0.2, 0.1, 1.0)), layer.shape_style(1)["fill"]
assert len(wm.undo_history()[0]) == steps + 1
ops.ed.undo()
assert close(layer.shape_style(1)["fill"], (0.2, 0.4, 0.9, 1.0))
# With only its Alpha other: the other's colour stays.
layer.select_points(list(range(8)))
assert wm.shape_card_edit(layer, 0, "fill_eyedropper", (0.9, 0.2, 0.1, 0.5))
assert close(layer.shape_style(1)["fill"], (0.2, 0.4, 0.9, 0.5)), layer.shape_style(1)["fill"]

# --- Alt: the topmost shape's fill or line, as stored ------------------------------------------------------------------
layer = scene()
under = _oanim.color_under(-0.8, 0.2)
assert under["found"] and close(under["color"], (0.9, 0.2, 0.1, 1.0)), under
assert under["label"].startswith("Fill colour") and "Ink | " in under["label"], under
# On its line (its leftmost place at y = 0.2, the curve bulging past the points; inside the line's drawn width): the
# line colour.
edge = min(x for x, y in layer.shape_outline(0)[0] if abs(y - 0.2) < 1e-3)
assert edge < -1.0, edge
under = _oanim.color_under(edge + 0.004, 0.2)
assert under["found"] and close(under["color"], (0.1, 0.1, 0.1, 1.0)) and under["label"].startswith("Line colour"), under
under = _oanim.color_under(0.2, 0.2)
assert under["found"] and close(under["color"], (0.2, 0.4, 0.9, 1.0)), under
# The alpha stored comes with it.
layer.set_shape_style(1, fill=(0.2, 0.4, 0.9, 0.25))
assert close(_oanim.color_under(0.2, 0.2)["color"], (0.2, 0.4, 0.9, 0.25))
# Just outside its line: nothing. Nothing there: no shape colour (the pixel), and no reason beyond that.
assert not _oanim.color_under(edge - 0.03, 0.2)["found"]
under = _oanim.color_under(3.0, 3.0)
assert not under["found"] and under["why"] == "", under
# A hidden shape isn't taken.
layer.set_shape_style(1, has_fill=False, has_outline=False)
assert not _oanim.color_under(0.2, 0.2)["found"]

# --- A line of more than one colour (Sub Colour): the pixel, and why ---------------------------------------------------
layer = scene()
ops.mesh.select_none()
layer.select_points([0, 1, 2, 3])
assert ops.brush.setting_set(setting="subColor", value="0.5") == {'FINISHED'}
edge = min(x for x, y in layer.shape_outline(0)[0] if abs(y - 0.2) < 1e-3)
under = _oanim.color_under(edge + 0.004, 0.2)
assert not under["found"] and "isn't one colour" in under["why"], under
assert _oanim.color_under(-0.8, 0.2)["found"], "its fill is still one colour"

# --- A raster layer's paint on top: the pixel; where it isn't painted, the shape under it ------------------------------
layer = scene()
assert ops.layer.new_raster() == {'FINISHED'}
paint = layers.active
paint.name = "Paint"
assert not _oanim.color_under(-0.8, 0.2)["why"], "nothing painted yet: the shape"
_oanim.layer_raster_fill(paint.id, -1500, -1500, 1500, 1500, 0.4, 0.5, 0.9, 1.0)
under = _oanim.color_under(-0.8, 0.2)
assert not under["found"] and "Paint" in under["why"], under

# --- A gradient on top: the pixel -------------------------------------------------------------------------------------
layer = scene()
assert ops.layer.new_gradient() == {'FINISHED'}
under = _oanim.color_under(-0.8, 0.2)
assert not under["found"] and "gradient" in under["why"], under

# --- The material eyedropper -----------------------------------------------------------------------------------------
assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
oanim.data.document.frame_current = 0
layer = layers.active
for i in range(3):
    square(layer, -1.5 + i * 0.6)
layer.set_shape_style(0, fill=(0.8, 0.6, 0.5, 1.0), line_width=0.03)
layer.set_shape_style(1, fill=(0.1, 0.2, 0.3, 0.5), line=(0.9, 0.9, 0.0, 1.0), line_width=0.01)


def pick(*shapes):
    ops.mesh.select_none()
    for s in shapes:
        layer.select_points(list(range(s * 4, s * 4 + 4)))


pick(0)
assert ops.material.new(name="Skin") == {'FINISHED'}
# A linked shape clicked: the selected shapes are linked to its material, one step.
pick(2)
steps = len(wm.undo_history()[0])
assert ops.mesh.style_copy_from(layer=str(layer.id), shape="0", what="MATERIAL") == {'FINISHED'}
assert layer.shape_material(2) == "Skin" and close(layer.shape_style(2)["fill"], (0.8, 0.6, 0.5, 1.0))
assert abs(layer.shape_style(2)["line_width"] - 0.03) < 1e-6
assert wm.undo_history()[0][-1] == "Link Skin" and len(wm.undo_history()[0]) == steps + 1
# Again: it has it already, nothing changes.
assert ops.mesh.style_copy_from(layer=str(layer.id), shape="0", what="MATERIAL") == {'CANCELLED'}
assert len(wm.undo_history()[0]) == steps + 1
# A shape with its own look clicked: they take that look as their own, unlinked (the material it had remembered).
assert ops.mesh.style_copy_from(layer=str(layer.id), shape="1", what="MATERIAL") == {'FINISHED'}
assert layer.shape_material(2) == "" and close(layer.shape_style(2)["fill"], (0.1, 0.2, 0.3, 0.5))
assert close(layer.shape_style(2)["line"], (0.9, 0.9, 0.0, 1.0)) and abs(layer.shape_style(2)["line_width"] - 0.01) < 1e-6
assert wm.undo_history()[0][-1] == "Take Look"
ops.ed.undo()
assert layer.shape_material(2) == "Skin", "undone: linked again"
# Nothing picked: nothing to give it to.
ops.mesh.select_none()
assert ops.mesh.style_copy_from(layer=str(layer.id), shape="0", what="MATERIAL") == {'CANCELLED'}
# The colour settings are still taken one at a time.
pick(2)
assert ops.mesh.style_copy_from(layer=str(layer.id), shape="1", what="LINE") == {'FINISHED'}
assert close(layer.shape_style(2)["line"], (0.9, 0.9, 0.0, 1.0))
assert ops.mesh.style_copy_from(layer=str(layer.id), shape="1", what="NOPE") == {'CANCELLED'}

# --- The keys in the status bar: their icons, the cue by the cursor without them.
icons = _oanim.status_key_icons("LMB Alt Esc RMB Shift X Space")
assert [i[0] for i in icons] == ["mouse_lmb", "key_empty2", "key_empty2", "mouse_rmb", "key_shift", "key_empty1",
                                 "key_empty3"], icons
assert [i[1] for i in icons] == ["", "Alt", "Esc", "", "", "X", "Space"], icons
widths = {i[0]: i[2] for i in icons}
assert all(w > 0 for w in widths.values()), "every icon's file is there: %r" % widths
assert widths["key_empty1"] == 16 and widths["key_empty2"] == 23 and widths["key_empty3"] == 30, widths
hints = _oanim.color_eyedropper_hints(False, False)
assert hints == [("LMB", "Sample"), ("Alt", "Shape's Own Colour"), ("Esc RMB", "Cancel")], hints
assert _oanim.color_eyedropper_hints(True, True)[0] == ("LMB", "Take Its Colour")
for alt, shape, label, known in [(False, False, "", False), (False, False, "", True), (True, False, "", True),
                                 (True, False, "paint on Paint", False), (True, True, "Fill colour  · Ink | Shape 1", False)]:
    cue = _oanim.color_eyedropper_cue(alt, shape, label, [1.0, 0.5, 0.0], known)
    assert "Esc" not in cue and "Alt" not in cue and "|  " not in cue.replace(" | Shape", ""), cue
assert _oanim.color_eyedropper_cue(False, False, "", [1, 0.5, 0], False) == "", "nothing to say: no cue"
assert _oanim.color_eyedropper_cue(False, False, "", [1, 0.5, 0], True) == "#FF8000"
assert _oanim.color_eyedropper_cue(True, True, "Fill colour", [1, 0.5, 0], False) == "Fill colour  #FF8000"
assert _oanim.color_eyedropper_cue(True, False, "", [1, 0.5, 0], False) == "Pixel (no shape here)"

# --- Every tool's hints in the status bar are key hints too, each key one with an icon (no key left as prose).
KNOWN = {"LMB", "RMB", "MMB", "LMBDrag", "RMBDrag", "MMBDrag", "LMB2", "Wheel", "Move", "Shift", "Ctrl", "Alt", "Esc",
         "Enter", "Tab", "Space", "Del"}
OWN = {"LMBDrag": "mouse_lmb_drag", "LMB2": "mouse_lmb_2x", "RMBDrag": "mouse_rmb_drag", "Wheel": "mouse_mmb_scroll"}
for key, icon in OWN.items():
    got = _oanim.status_key_icons(key)
    assert got[0][0] == icon and got[0][2] == 16, got


def check_hints(what):
    hints = _oanim.tool_status_hints()
    assert hints, "%s has hints" % what
    for keys, text in hints:
        for k in keys.split():
            assert k in KNOWN or (len(k) == 1 and k.isalnum()), "%s: unknown key %r" % (what, k)
        assert text and "|" not in text and not text.startswith("Click") and "Esc" not in text, (what, text)
        if not keys:
            assert text.startswith("Selected:") or text == "Nothing Selected", (what, text)
    return hints


ops.layer.new()
for op, kw in [("tool_transform_layer", {}), ("tool_select_layer", {}), ("tool_shape", {}), ("tool_cursor", {}),
               ("tool_annotate", {}), ("tool_annotate", {"mode": "ERASER"}),
               ("tool_annotate", {"mode": "LINE"}), ("tool_motion_path", {})]:
    assert getattr(ops.wm, op)(**kw) == {'FINISHED'}, op
    check_hints(op + str(kw))
assert ops.wm.tool_select_layer() == {'FINISHED'}
assert ("Shift LMB", "Add and Keep Picking") in check_hints("select layer")
assert ops.mesh.knife() == {'FINISHED'}
assert ("Shift LMB", "Add and Keep the Knife") in check_hints("knife")
assert ops.wm.tool_transform_layer() == {'FINISHED'}
assert ("Shift", "Keep Proportions") in check_hints("transform layer")
# The raster selection's: its kind's keys, then how much is selected.
assert ops.layer.new_raster() == {'FINISHED'}
assert ops.wm.tool_select() == {'FINISHED'}
hints = check_hints("raster select")
assert hints[0] == ("LMBDrag", "Box or Circle") and ("Ctrl Shift", "Invert") in hints, hints
assert hints[-1] == ("", "Nothing Selected"), hints

print("eyedroppers: ok")
