"""The raster selection (data/raster_mask.hh): Box, Lasso and Magic Wand, the five modes, what changes a selection, and
what is done to the pixels it holds: painting inside it, Fill, Clear, Copy to New Layer and Move Pixels. Undo, the
ViewportActionPanel, keys and tools.

Run with:  OpenAnimate --background --python tests/test_raster_selection.py
"""

import os
import tempfile

import _oanim
import oanim

wm, ops = oanim.wm, oanim.ops


def fresh():
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    return oanim.data.layers.active


doc = oanim.data.document
W, H = doc.width, doc.height
PS = 2.0 / H


def sel(x, y):
    return _oanim.raster_selection_at(x, y)


def window():
    s = _oanim.raster_selection()
    return s and (s["x"], s["y"], s["width"], s["height"])


def box(x, y, w, h, mode="NEW", circle="0"):
    return ops.raster.select_box(x=str(x), y=str(y), width=str(w), height=str(h), mode=mode, circle=circle)


def fill(layer, x0, y0, x1, y1, color=(1.0, 0.0, 0.0, 1.0)):
    """The document's pixels [x0, x1) x [y0, y1), rows down."""
    _oanim.layer_raster_fill(layer.id, x0 - W // 2, H // 2 - y1, x1 - W // 2, H // 2 - y0, *color)


def pixel(layer, x, y):
    return layer.raster_pixel((x + 0.5 - W / 2) * PS, (H / 2 - y - 0.5) * PS)


def near(a, b, by=0.01):
    return all(abs(u - v) <= by for u, v in zip(a, b))


CLEAR = (0.0, 0.0, 0.0, 0.0)

# --- Box and Circle ----------------------------------------------------------------------------------------------------
layer = fresh()
assert _oanim.raster_selection() is None and sel(5, 5) == 0
assert box(10, 20, 30, 40) == {"FINISHED"}
assert window() == (10, 20, 30, 40) and _oanim.raster_selection()["count"] == 30 * 40
assert [sel(9, 30), sel(10, 20), sel(39, 59), sel(40, 59), sel(39, 60)] == [0, 255, 255, 0, 0]
box(100, 100, 60, 40, circle="1")
assert window() == (100, 100, 60, 40)
assert sel(130, 120) == 255 and sel(101, 101) == 0, "the box's corner is outside the ellipse"
edge = [sel(x, 120) for x in range(98, 162)] + [sel(x, 108) for x in range(98, 162)]
assert any(0 < v < 255 for v in edge), "its edge is soft"
assert abs(_oanim.raster_selection()["count"] - 3.14159 * 30 * 20) < 30
assert _oanim.raster_select_settings()["circle"], "the header takes the shape"

# Off the frame, and bigger than it, too: the canvas has no end.
box(-50, -60, 20, 20)
assert window() == (-50, -60, 20, 20) and sel(-45, -50) == 255

# --- Modes -------------------------------------------------------------------------------------------------------------
for mode, want in (("NEW", (0, 255, 255)), ("ADD", (255, 255, 255)), ("SUBTRACT", (255, 0, 0)),
                   ("INVERT", (255, 0, 255)), ("INTERSECT", (0, 255, 0))):
    box(0, 0, 20, 20)
    assert box(10, 0, 20, 20, mode) == {"FINISHED"}
    assert (sel(5, 5), sel(15, 5), sel(25, 5)) == want, mode
assert box(0, 0, 5, 5, "SIDEWAYS") == {"CANCELLED"}

# --- The panel: run again with other numbers, from what there was before -----------------------------------------------
box(0, 0, 20, 20)
box(100, 0, 20, 20, "ADD")
assert wm.redo_last(x=200, circle=True) == "FINISHED"
assert sel(5, 5) == 255 and sel(110, 5) == 0 and sel(210, 10) == 255 and sel(200, 0) < 128
assert wm.redo_last(x=100, circle=False) == "FINISHED"
assert sel(5, 5) == 255 and sel(101, 1) == 255 and sel(210, 10) == 0
# --- Undo and redo -----------------------------------------------------------------------------------------------------
assert sel(5, 5) and sel(110, 5)
ops.ed.undo()
assert sel(5, 5) == 255 and sel(110, 5) == 0
ops.ed.redo()
assert sel(110, 5) == 255

# --- Lasso -------------------------------------------------------------------------------------------------------------
assert ops.raster.select_lasso(points="10,10 50,10 50,50", mode="NEW", antialias="1") == {"FINISHED"}
assert sel(45, 15) == 255 and sel(15, 45) == 0
diagonal = [sel(i, i) for i in range(12, 48)]
assert all(0 < v < 255 for v in diagonal), diagonal
ops.raster.select_lasso(points="10,10 50,10 50,50", mode="NEW", antialias="0")
assert {sel(x, y) for x in range(8, 53) for y in range(8, 53)} <= {0, 255}
assert ops.raster.select_lasso(points="10,10 50,10") == {"CANCELLED"}

# --- All, None, Invert ---------------------------------------------------------------------------------------------------
ops.raster.select_all()
assert sel(0, 0) == sel(W + 500, -300) == 255
box(10, 10, 10, 10)
ops.raster.select_invert()
assert sel(15, 15) == 0 and sel(5, 5) == 255 and sel(-900, 4000) == 255
ops.raster.select_invert()
assert window() == (10, 10, 10, 10)
assert ops.raster.select_none() == {"FINISHED"} and _oanim.raster_selection() is None
assert "CANCELLED" in ops.raster.select_none() or _oanim.raster_selection() is None
ops.raster.select_invert()
assert sel(3, 3) == 255, "the opposite of nothing is everything"

# --- Expand, Border, Smooth, Feather ---------------------------------------------------------------------------------------
box(100, 100, 40, 40)
ops.raster.select_expand(amount="5")
assert sel(95, 120) == 255 and sel(94, 120) == 0 and sel(120, 144) == 255
assert sel(95, 95) == 255, "a box stays one"
box(100, 100, 40, 40)
ops.raster.select_expand(amount="-5")
assert window() == (105, 105, 30, 30)
box(100, 100, 40, 40)
ops.raster.select_border(width="6")
assert sel(120, 120) == 0 and sel(100, 120) == 255 and sel(90, 120) == 0
box(100, 100, 40, 40)
ops.raster.select_smooth(radius="8")
assert sel(100, 100) < 128 and sel(120, 120) == 255 and sel(100, 120) >= 127
box(100, 100, 40, 40)
ops.raster.select_feather(radius="6")
row = [sel(x, 120) for x in range(88, 121)]
assert row == sorted(row) and len(set(row)) > 6 and row[0] == 0 and row[-1] >= 250, row

# --- The Magic Wand ----------------------------------------------------------------------------------------------------
layer = fresh()
fill(layer, 100, 100, 200, 200)
fill(layer, 300, 100, 350, 150)
fill(layer, 120, 120, 140, 140, (0.9, 0.0, 0.0, 1.0))


def wand(x, y, tolerance=5, **more):
    args = {"expand": 0, "contiguous": 1, "antialias": 0, "sample": "ACTIVE", "mode": "NEW", **more}
    return ops.raster.select_wand(x=str(x), y=str(y), tolerance=str(tolerance),
                                  **{k: str(v) for k, v in args.items()})


assert wand(110, 110, 0.5) == {"FINISHED"}
assert sel(150, 110) == 255 and sel(130, 130) == 0 and sel(99, 110) == 0 and sel(320, 120) == 0
assert _oanim.raster_selection()["count"] == 100 * 100 - 20 * 20
wand(110, 110, 30)
assert sel(130, 130) == 255, "within the tolerance"
# Just past it: partly, or not at all.
wand(110, 110, 9, antialias=1)
assert 0 < sel(130, 130) < 255, sel(130, 130)
wand(110, 110, 9, antialias=0)
assert sel(130, 130) == 0
wand(110, 110, 0.5, contiguous=0)
assert sel(320, 120) == 255, "anywhere"
wand(110, 110, 30, expand=3)
assert sel(97, 150) == 255 and sel(96, 150) == 0
wand(110, 110, 30, expand=-3)
assert sel(102, 150) == 0 and sel(103, 150) == 255
wand(0, 0, 5, antialias=1)
assert sel(0, 0) == 255 and sel(150, 150) == 0 and sel(99, 110) == 255, "the empty round it"
wand(310, 110, 5, mode="ADD")
assert sel(310, 110) == 255 and sel(0, 0) == 255
settings = _oanim.raster_select_settings()
assert settings["sample"] == "ACTIVE" and abs(settings["tolerance"] - 5) < 1e-6
assert wand(0, 0, sample="MARS") == {"CANCELLED"}

# All Layers sees the ones under it, over the background; Active Layer doesn't.
assert ops.layer.new_raster() == {"FINISHED"}
top = oanim.data.layers.active
assert top.id != layer.id
wand(110, 110, 30, sample="ALL")
assert sel(150, 110) == 255 and sel(50, 50) == 0, "the lower layer's red"
wand(110, 110, 30, sample="ACTIVE")
assert sel(50, 50) == 255, "an empty layer is all one"

# Grow: out over the touching pixels alike.
wand(0, 0, 5, sample="ALL")
box(110, 110, 5, 5)
ops.raster.select_grow(tolerance="0.5")
assert sel(190, 190) == 255 and sel(50, 50) == 0 and sel(320, 120) == 0

# Line Art: walls the wand stops at, on a layer it isn't on.
layer = fresh()
art = layer
art.line_art = True
for x0, y0, x1, y1 in ((400, 400, 600, 404), (400, 596, 600, 600), (400, 400, 404, 600), (596, 400, 600, 600)):
    fill(art, x0, y0, x1, y1, (0.0, 0.0, 0.0, 1.0))
fill(art, 800, 400, 900, 500)
assert ops.layer.new_raster() == {"FINISHED"}
color = oanim.data.layers.active
wand(500, 500, 20, sample="LINE_ART")
assert sel(500, 500) == 255 and sel(410, 410) == 255 and sel(300, 500) == 0
assert sel(398, 500) == 0
# A line on a layer that isn't marked is no wall.
fill(color, 480, 400, 484, 600, (0.0, 0.0, 0.0, 1.0))
wand(500, 500, 20, sample="LINE_ART")
assert sel(500, 500) == 255 and sel(450, 500) == 255

# --- Painting stays inside it --------------------------------------------------------------------------------------------
layer = fresh()
ops.draw.preset_load(name="Ink")
ops.brush.setting_set(setting="drawSize", value="0.05", target="TOOL")
ops.brush.setting_set(setting="stabilizeWindow", value="0", target="TOOL")
samples = ";".join("%f,0.0,1.0,%f" % (-0.5 + i / 59, i / 119) for i in range(60))
mid = H // 2
box(W // 2 - 50, 0, 100, mid)
for live in ("0", "1"):
    assert ops.draw.stroke(samples=samples, pixel=PS, live=live) == {"FINISHED"}
    assert pixel(layer, W // 2, mid - 1)[3] > 0.9, "painted inside"
    assert pixel(layer, W // 2, mid)[3] == 0.0 and pixel(layer, W // 2 - 51, mid - 1)[3] == 0.0, "and not outside"
    assert pixel(layer, W // 2 + 50, mid - 1)[3] == 0.0 and pixel(layer, W // 2 + 49, mid - 1)[3] > 0.9
    ops.ed.undo()
ops.raster.select_none()
ops.draw.stroke(samples=samples, pixel=PS)
assert pixel(layer, W // 2, mid)[3] > 0.9, "no selection: anywhere"
# An eraser too.
box(W // 2 - 50, 0, 100, mid)
ops.draw.stroke(samples=samples, pixel=PS, erase="1")
assert pixel(layer, W // 2, mid - 1)[3] < 0.1 and pixel(layer, W // 2, mid)[3] > 0.9

# --- Fill, Clear ---------------------------------------------------------------------------------------------------------
layer = fresh()
box(100, 100, 50, 50)
assert ops.raster.fill() == {"FINISHED"}
filled = pixel(layer, 120, 120)
assert filled[3] == 1.0 and pixel(layer, 99, 120) == CLEAR and pixel(layer, 150, 120) == CLEAR
ops.ed.undo()
assert pixel(layer, 120, 120) == CLEAR and sel(120, 120) == 255
ops.ed.redo()
# A soft edge fills as far as it is selected.
box(300, 100, 50, 50)
ops.raster.select_feather(radius="8")
ops.raster.fill()
a = pixel(layer, 300, 125)[3]
assert 0.2 < a < 0.8 and abs(a - sel(300, 125) / 255) < 0.01
# A selection without end fills the frame.
box(0, 0, W, 10)
ops.raster.select_invert()
ops.raster.fill()
assert pixel(layer, 5, 5) == CLEAR and pixel(layer, 5, 500)[3] == 1.0 and pixel(layer, W + 40, 500) == CLEAR
box(0, 490, 20, 20)
ops.raster.clear()
assert pixel(layer, 5, 500) == CLEAR and pixel(layer, 25, 500)[3] == 1.0

# --- Copy to New Layer -----------------------------------------------------------------------------------------------------
layer = fresh()
fill(layer, 100, 100, 200, 200)
layer.name = "Paint"
box(150, 100, 200, 50)
assert ops.raster.copy_to_layer() == {"FINISHED"}
copy = oanim.data.layers.active
assert copy.name == "Paint Copy" and copy.type == "RASTER", copy.name
assert near(pixel(copy, 160, 120), (1, 0, 0, 1)) and pixel(copy, 140, 120) == CLEAR and pixel(copy, 160, 160) == CLEAR
assert near(pixel(layer, 160, 120), (1, 0, 0, 1)), "the original keeps its"
names = [l.name for l in oanim.data.layers]
box(800, 800, 20, 20)
assert ops.raster.copy_to_layer() == {"CANCELLED"} and [l.name for l in oanim.data.layers] == names

# --- Move Pixels -------------------------------------------------------------------------------------------------------------
layer = fresh()
fill(layer, 100, 100, 200, 200)
fill(layer, 320, 100, 340, 120, (0.0, 0.0, 1.0, 1.0))
box(100, 100, 50, 50)
assert ops.raster.move_pixels(x="220", y="-30") == {"FINISHED"}
assert pixel(layer, 110, 110) == CLEAR and near(pixel(layer, 160, 110), (1, 0, 0, 1))
assert near(pixel(layer, 325, 110), (1, 0, 0, 1)), "over what is there"
assert near(pixel(layer, 360, 75), (1, 0, 0, 1)) and pixel(layer, 360, 69) == CLEAR
assert window() == (320, 70, 50, 50), "the selection went with them"
ops.ed.undo()
assert near(pixel(layer, 110, 110), (1, 0, 0, 1)) and window() == (100, 100, 50, 50)
assert ops.raster.move_pixels(x="0", y="0") == {"CANCELLED"}
# On a layer scaled to half and shifted: the pixels move by the document's.
layer.scale_x = layer.scale_y = 0.5
box(0, 0, W, H)
corner = (W / 2 + (100 - W / 2) * 0.5, H / 2 + (100 - H / 2) * 0.5)
x, y = int(corner[0]) + 4, int(corner[1]) + 4


def shown(x, y):
    return layer.raster_pixel((x + 0.5 - W / 2) * PS * 2, (H / 2 - y - 0.5) * PS * 2)


assert shown(x, y)[3] == 1.0 and shown(x + 60, y)[3] == 0.0
ops.raster.move_pixels(x="60", y="0")
assert shown(x + 60, y)[3] == 1.0 and shown(x, y)[3] == 0.0 and shown(x + 30, y)[3] == 0.0

# --- Where pixels can't change ---------------------------------------------------------------------------------------------
layer = fresh()
fill(layer, 0, 0, 50, 50)
box(0, 0, 20, 20)
layer.locked = True
assert ops.raster.clear() == {"CANCELLED"} and ops.raster.fill() == {"CANCELLED"}
assert ops.raster.move_pixels(x="5", y="5") == {"CANCELLED"}
layer.locked = False
doc = oanim.data.document
doc.frame_current = 4
assert ops.raster.clear() == {"CANCELLED"}
assert box(5, 5, 5, 5) == {"FINISHED"}, "selecting works on any frame"
doc.frame_current = 0
# Not on another kind of layer; the selection stays meanwhile.
assert ops.layer.new() == {"FINISHED"}
assert not ops.raster.select_all.poll()
assert sel(6, 6) == 255

# --- Keys and tools --------------------------------------------------------------------------------------------------------
layer = fresh()
ops.wm.tool_select()
assert wm.tool() == "SELECT" and _oanim.raster_select_settings()["kind"] == "BOX"
for kind in ("LASSO", "WAND", "BOX"):
    assert wm.event_simulate("W", area="Viewport")
    assert _oanim.raster_select_settings()["kind"] == kind
ops.wm.tool_select(kind="WAND")
assert _oanim.raster_select_settings()["kind"] == "WAND"
assert wm.event_simulate("T", area="Viewport") and _oanim.raster_select_settings()["kind"] == "BOX"
assert wm.event_simulate("A", area="Viewport") and sel(3, 3) == 255
assert wm.event_simulate("A", alt=True, area="Viewport") and _oanim.raster_selection() is None
box(0, 0, 10, 10)
assert wm.event_simulate("I", ctrl=True, area="Viewport") and sel(3, 3) == 0 and sel(30, 30) == 255
fill(layer, 100, 100, 150, 150)
box(100, 100, 20, 20)
assert wm.event_simulate("X", area="Viewport") and pixel(layer, 110, 110) == CLEAR
ops.ed.undo()
box(100, 100, 20, 20)
assert wm.event_simulate("J", ctrl=True, area="Viewport") and oanim.data.layers.active.id != layer.id
assert wm.event_simulate("B", area="Viewport") and wm.tool() == "DRAW"

# --- How it is shown: the project's, saved; the selection isn't ----------------------------------------------------------
overlays = wm.overlays()
assert overlays["raster_selection"] and not overlays["raster_mask"]
wm.set_overlay("raster_mask", True)
wm.set_overlay("raster_mask_color", (0.25, 0.5, 0.75))
wm.set_overlay("raster_mask_opacity", 0.5)
wm.set_overlay("raster_selection", False)
path = os.path.join(tempfile.mkdtemp(), "selection.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
ops.wm.read_homefile(confirmed="1")
assert not wm.overlays()["raster_mask"]
assert ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
overlays = wm.overlays()
assert overlays["raster_mask"] and not overlays["raster_selection"]
assert near(overlays["raster_mask_color"], (0.25, 0.5, 0.75), 1e-6) and abs(overlays["raster_mask_opacity"] - 0.5) < 1e-6
assert _oanim.raster_selection() is None
wm.set_overlay("raster_mask_opacity", 4.0)
assert abs(wm.overlays()["raster_mask_opacity"] - 0.9) < 1e-6

print("raster selection: ok")
