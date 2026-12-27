"""Transform Pixels (data/pixel_transform.hh, ops/raster_transform_ops.cc): the box on a raster layer's selected pixels.
They lift at the first change and stay lifted; every change is an undo step worked from the pixels as lifted, its values
in the ViewportActionPanel; Apply lays them down with the selection in its new shape, Cancel puts both back, and
anything else that changes the document applies first. Keys: Ctrl T, Enter, Esc, W, the arrows.

Run with:  OpenAnimate --background --python tests/test_transform_pixels.py
"""

import _oanim
import oanim

wm, ops = oanim.wm, oanim.ops
OK, NO = {"FINISHED"}, {"CANCELLED"}


def fresh():
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == OK
    return oanim.data.layers.active


doc = oanim.data.document
W, H = doc.width, doc.height
PS = 2.0 / H
CLEAR = (0.0, 0.0, 0.0, 0.0)
RED, BLUE = (1.0, 0.0, 0.0, 1.0), (0.0, 0.0, 1.0, 1.0)


def fill(layer, x0, y0, x1, y1, color=RED):
    """The document's pixels [x0, x1) x [y0, y1), rows down."""
    _oanim.layer_raster_fill(layer.id, x0 - W // 2, H // 2 - y1, x1 - W // 2, H // 2 - y0, *color)


def pixel(layer, x, y):
    return layer.raster_pixel((x + 0.5 - W / 2) * PS, (H / 2 - y - 0.5) * PS)


def near(a, b, by=0.01):
    return all(abs(u - v) <= by for u, v in zip(a, b))


def window():
    s = _oanim.raster_selection()
    return s and (s["x"], s["y"], s["width"], s["height"])


def box(x, y, w, h):
    return ops.raster.select_box(x=str(x), y=str(y), width=str(w), height=str(h), mode="NEW", circle="0")


def up():
    return ops.raster.transform_apply.poll()


def picture(layer):
    """A coarse look at the drawing round the box: every fourth pixel of (60..300)^2."""
    return [tuple(round(c, 3) for c in pixel(layer, x, y)) for y in range(60, 300, 4) for x in range(60, 300, 4)]


def drawing():
    """A red square (100..200) with a blue strip down its left side."""
    layer = fresh()
    fill(layer, 100, 100, 200, 200)
    fill(layer, 100, 100, 110, 200, BLUE)
    box(100, 100, 100, 100)
    return layer


# --- Lifting, moving, undo ------------------------------------------------------------------------------------------------
layer = drawing()
before = picture(layer)
assert not up() and ops.raster.transform_move.poll() is False
assert ops.raster.transform_start() == OK and up()
assert picture(layer) == before, "the box goes round them; nothing lifts till a change"
assert ops.raster.transform_start.poll() is False, "one box at a time"
assert ops.raster.transform_move(x="50", y="0") == OK
assert pixel(layer, 120, 150) == CLEAR, "a hole where they were"
assert near(pixel(layer, 155, 150), BLUE) and near(pixel(layer, 240, 150), RED) and pixel(layer, 250, 150) == CLEAR
assert window() == (150, 100, 100, 100), "the selection goes with them"
assert ops.raster.transform_move(x="30", y="20") == OK
assert near(pixel(layer, 185, 170), BLUE) and near(pixel(layer, 270, 210), RED) and pixel(layer, 160, 150) == CLEAR
assert window() == (180, 120, 100, 100)
# The panel: the last change done again from where it started.
last = wm.last_operation()
assert last and last[0] == "raster.transform_move", last
assert wm.redo_last(x="0", y="-50") == "FINISHED"
assert near(pixel(layer, 155, 60), BLUE) and pixel(layer, 155, 160) == CLEAR and window() == (150, 50, 100, 100)
ops.ed.undo()
assert near(pixel(layer, 155, 150), BLUE) and window() == (150, 100, 100, 100) and up()
# A scale past what can be worked out is refused, the pixels left where they are.
assert ops.raster.transform_scale(x="10000000", y="100") != OK
assert near(pixel(layer, 155, 150), BLUE) and window() == (150, 100, 100, 100)
ops.ed.undo()
assert picture(layer) == before and window() == (100, 100, 100, 100) and up(), "past the first: the pixels go down"
ops.ed.undo()
assert not up(), "and then the box goes"

# --- Every change from the pixels as lifted: resampled once ---------------------------------------------------------------
layer = drawing()
ops.raster.transform_start()
for _ in range(8):
    assert ops.raster.transform_rotate(angle="45") == OK
assert picture(layer) == before or all(near(a, b, 0.02) for a, b in zip(picture(layer), before)), \
    "eight turns of 45 degrees: as it was, not blurred eight times"

# --- Rotate, Scale, Flip, Shear --------------------------------------------------------------------------------------------
layer = drawing()
ops.raster.transform_start()
assert ops.raster.transform_rotate(angle="90") == OK
assert near(pixel(layer, 150, 195), BLUE) and near(pixel(layer, 105, 150), RED), "counter-clockwise: the left side down"
ops.raster.transform_cancel()
assert picture(layer) == before and window() == (100, 100, 100, 100) and not up(), "Cancel puts both back"

layer = drawing()
ops.raster.transform_start()
assert ops.raster.transform_scale(x="200", y="100", origin_x=str((100 - W / 2) * PS), origin_y="0") == OK
assert near(pixel(layer, 115, 150), BLUE) and near(pixel(layer, 290, 150), RED) and pixel(layer, 302, 150) == CLEAR
x, y, w, h = window()
assert abs(x - 100) <= 1 and y == 100 and abs(w - 200) <= 2 and h == 100, window()

layer = drawing()
ops.raster.transform_start()
assert ops.raster.transform_flip(axis="HORIZONTAL") == OK
assert near(pixel(layer, 195, 150), BLUE) and near(pixel(layer, 105, 150), RED)
assert wm.redo_last(axis="VERTICAL") == "FINISHED"
assert near(pixel(layer, 105, 150), BLUE) and near(pixel(layer, 195, 150), RED)

layer = drawing()
ops.raster.transform_start()
assert ops.raster.transform_shear(amount="45", along="X", anchor_y=str((H / 2 - 200) * PS)) == OK
# The bottom stays; the top slides right by the box's height.
assert near(pixel(layer, 105, 198), BLUE) and near(pixel(layer, 205, 102), BLUE) and pixel(layer, 105, 102) == CLEAR
# The box leans with it and stays leaning: a corner then distorted bends the leaning box, so the top's left end stays
# (a box squared round it again would have that end halfway along its top and moved it).
assert ops.raster.transform_distort(handle="2", x="30", y="0") == OK
assert near(pixel(layer, 205, 102), BLUE) and near(pixel(layer, 105, 198), BLUE), pixel(layer, 205, 102)
# Reset (the header's: the box turned back to 0) squares it round the pixels, which stay: a corner then distorted
# bends the square box, so the top's left end moves with it.
layer = drawing()
ops.raster.transform_start()
assert ops.raster.transform_shear(amount="45", along="X", anchor_y=str((H / 2 - 200) * PS)) == OK
sheared = picture(layer)
assert ops.raster.transform_turn_box(angle="0") == OK and picture(layer) == sheared
assert ops.raster.transform_distort(handle="2", x="30", y="0") == OK
assert pixel(layer, 205, 102)[3] < 0.5 and near(pixel(layer, 105, 198), BLUE), pixel(layer, 205, 102)

# --- Interpolation -------------------------------------------------------------------------------------------------------
layer = drawing()
ops.raster.transform_start()
ops.raster.transform_rotate(angle="30")
soft = [p for p in picture(layer) if 0.02 < p[3] < 0.98]
assert soft, "Smooth reads between pixels at the edges"
assert ops.raster.transform_interpolation(interpolation="NEAREST") == OK
assert not [p for p in picture(layer) if 0.02 < p[3] < 0.98], "Nearest: whole pixels"

# --- Distort keeps its box bent; Warp ------------------------------------------------------------------------------------------
layer = drawing()
ops.raster.transform_start()
assert ops.raster.transform_distort(handle="2", x="30", y="0") == OK
assert ops.raster.transform_distort(handle="2", x="30", y="0") == OK
twice = picture(layer)
layer = drawing()
ops.raster.transform_start()
ops.raster.transform_distort(handle="2", x="60", y="0")
assert all(near(a, b) for a, b in zip(picture(layer), twice)), "the second drag goes on bending the same corner"
assert pixel(layer, 250, 102)[3] > 0.5 and pixel(layer, 250, 198)[3] == 0.0
# A move in between carries the bent box's corners along (the move goes into the Distort's own change, not a change of
# its own), so the box stays bent and a second drag of the corner goes on bending the same corner: the same as one
# drag of the whole way, then the move. (Were the move a change of its own, the second drag would bend a fresh box
# squared round the bent one, whose corner isn't the picture's, and the corner would move far less.)
layer = drawing()
ops.raster.transform_start()
assert ops.raster.transform_distort(handle="2", x="-60", y="40") == OK
assert ops.raster.transform_move(x="20", y="0") == OK
once = picture(layer)
layer = drawing()
ops.raster.transform_start()
assert ops.raster.transform_distort(handle="2", x="-30", y="40") == OK
assert ops.raster.transform_move(x="20", y="0") == OK
assert ops.raster.transform_distort(handle="2", x="-30", y="0") == OK
assert all(near(a, b) for a, b in zip(picture(layer), once)), "the move kept the box bent on the picture's corners"

layer = drawing()
ops.raster.transform_start()
assert ops.raster.transform_warp(cells="3", node="15", x="40", y="-40") == OK
assert pixel(layer, 230, 75)[3] > 0.5 and pixel(layer, 105, 198)[3] > 0.5, "the top right corner pulled out"
assert window()[1] < 100

# --- Turn Box, Move Pivot ---------------------------------------------------------------------------------------------------
layer = drawing()
ops.raster.transform_start()
assert ops.raster.transform_turn_box(angle="45") == OK and picture(layer) == before, "the box turns, the pixels stay"
assert ops.raster.transform_pivot(x="-50", y="-50") == OK and picture(layer) == before
assert ops.raster.transform_rotate(angle="180") == OK
# About the pivot (the top left corner): the square ends up above and to its left.
assert near(pixel(layer, 50, 50), RED) and near(pixel(layer, 95, 50), BLUE) and pixel(layer, 150, 150) == CLEAR

# --- Apply; anything else applies first ------------------------------------------------------------------------------------
layer = drawing()
ops.raster.transform_start()
ops.raster.transform_move(x="50", y="0")
moved = picture(layer)
assert ops.raster.transform_apply() == OK and not up()
assert picture(layer) == moved and window() == (150, 100, 100, 100), "laid down; the selection keeps its new shape"
ops.ed.undo()
assert up() and picture(layer) == moved
ops.raster.transform_move(x="10", y="0")
assert ops.raster.select_all() == OK and not up(), "another operator applies first"
assert near(pixel(layer, 165, 150), BLUE)
ops.ed.undo()
assert up(), "undone, the box is back"

# --- Nothing selected: the whole layer; nothing there: nothing to do ------------------------------------------------------
layer = drawing()
ops.raster.select_none()
assert ops.raster.transform_start() == OK
ops.raster.transform_move(x="0", y="40")
assert near(pixel(layer, 105, 230), BLUE) and pixel(layer, 105, 110) == CLEAR
assert _oanim.raster_selection() is None
fresh()
assert ops.raster.transform_start() == NO and not up()
layer = drawing()
layer.locked = True
assert ops.raster.transform_start() == NO
layer.locked = False

# --- Keys --------------------------------------------------------------------------------------------------------------------
layer = drawing()
ops.wm.tool_select()
assert wm.event_simulate("T", ctrl=True, area="Viewport") and up()
assert wm.event_simulate("RIGHT_ARROW", area="Viewport") and window() == (101, 100, 100, 100)
assert wm.event_simulate("DOWN_ARROW", shift=True, area="Viewport") and window() == (101, 110, 100, 100)
assert wm.last_operation()[1]["y"] in ("10", "10.0") and wm.last_operation()[0].startswith("raster.transform_nudge")
assert wm.event_simulate("W", area="Viewport") and _oanim.raster_select_settings()["kind"] == "BOX", \
    "W is Warp's while the box is up, not the next select tool"
assert wm.event_simulate("ESC", area="Viewport") and not up()
assert picture(layer) == before and window() == (100, 100, 100, 100)
assert wm.event_simulate("T", ctrl=True, area="Viewport") and up()
assert wm.event_simulate("LEFT_ARROW", area="Viewport")
assert wm.event_simulate("RET", area="Viewport") and not up() and window() == (99, 100, 100, 100)
assert wm.event_simulate("W", area="Viewport") and _oanim.raster_select_settings()["kind"] == "LASSO"

print("transform pixels: ok")
