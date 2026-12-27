"""The Sculpt tool on a raster layer: Liquify brushes as a live warp
(raster.warp_stroke). Push moves the paint along the pen's way, Twirl turns it (the other way with other_way), Pinch
draws it in to the middle and Bloat pushes it out, Smooth evens the warp out and Reconstruct takes it back; a place
gone over again reads the untouched picture (no blur building up); Restore All (the header's Cancel), Reconstruct
(raster.warp_reconstruct, no button) and Apply; the Falloff; each stroke
one undo step, and any other change applies the warp first; the raster selection holds what is outside it; Pin
Edges; pushed paint grows the layer; the setup frame only.

Run with:  OpenAnimate --background --python tests/test_raster_sculpt.py
"""

import _oanim
import oanim

ops = oanim.ops
doc = oanim.data.document
W, H = doc.width, doc.height
PS = 2.0 / H
INK = (0.1, 0.1, 0.1, 1.0)


def fresh():
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    oanim.wm.set_raster_sculpt(brush="PUSH", pressure=1.0, falloff="SMOOTH", rate=0.6, pin=True, twirl_ccw=False,
                               bloat=False, pressure_pen=True, radius_pen=False)
    return oanim.data.layers.active


def paint(layer, x0, y0, x1, y1, color=INK):
    """The document's pixels [x0, x1) x [y0, y1), rows down."""
    _oanim.layer_raster_fill(layer.id, x0 - W // 2, H // 2 - y1, x1 - W // 2, H // 2 - y0, *color)


def pixel(layer, x, y):
    return layer.raster_pixel((x + 0.5 - W / 2) * PS, (H / 2 - y - 0.5) * PS)


def ink(layer, x, y):
    return pixel(layer, x, y)[3] > 0.5


def at(x, y):
    """Document space of the document's pixel (x, y)."""
    return ((x + 0.5 - W / 2) * PS, (H / 2 - y - 0.5) * PS)


def stroke(places, radius_px, **kw):
    pts = " ".join("%r %r" % at(x, y) for x, y in places)
    args = {"points": pts, "radius": str(radius_px * PS)}
    args.update({k: str(v) for k, v in kw.items()})
    return ops.raster.warp_stroke(**args)


def ink_columns(layer, y, x0, x1):
    return [x for x in range(x0, x1) if ink(layer, x, y)]


def snapshot(layer, box):
    x0, y0, x1, y1 = box
    return [pixel(layer, x, y) for y in range(y0, y1, 3) for x in range(x0, x1, 3)]


def warp():
    return _oanim.raster_warp_info()


# --- Push moves the paint along the pen's way, where the brush is -----------------------------------------------------
layer = fresh()
paint(layer, 500, 300, 510, 500)
before = ink_columns(layer, 400, 450, 600)
assert before == list(range(500, 510)), before
assert stroke([(505, 400), (515, 400), (525, 400), (535, 400)], 40, brush="PUSH") == {"FINISHED"}
row = ink_columns(layer, 400, 450, 600)
assert row and min(row) > 515, ("Push should carry the stripe right", row)
assert ink_columns(layer, 320, 450, 600) == before, "far from the brush nothing moves"
info = warp()
assert info and info["layer"] == layer.id and info["strokes"] == 1 and info["longest"] > 20, info

# --- Each stroke reads the picture as painted: going over again leaves solid ink, not a blur --------------------------
for _ in range(4):
    assert stroke([(560, 380), (560, 400), (560, 420)], 50, brush="PUSH") == {"FINISHED"}
    assert stroke([(560, 420), (560, 400), (560, 380)], 50, brush="PUSH") == {"FINISHED"}
row = [pixel(layer, x, 400)[3] for x in range(450, 650)]
assert max(row) > 0.98, "the pushed stripe stays solid ink"
assert warp()["strokes"] == 9

# --- Restore All: the pixels as they were, the warp gone --------------------------------------------------------------
box = (440, 280, 660, 520)
layer2 = fresh()
paint(layer2, 500, 300, 510, 500)
original = snapshot(layer2, box)
tiles_before = len(layer2.raster_tiles)
assert stroke([(505, 400), (530, 400)], 40) == {"FINISHED"}
assert snapshot(layer2, box) != original
assert ops.raster.warp_restore() == {"FINISHED"}
assert snapshot(layer2, box) == original, "Restore All puts the picture back exactly"
assert warp() is None
assert len(layer2.raster_tiles) == tiles_before

# --- Undo takes a stroke back, redo does it again -------------------------------------------------------------------
assert stroke([(505, 400), (530, 400)], 40) == {"FINISHED"}
pushed = snapshot(layer2, box)
assert stroke([(505, 360), (480, 360)], 40) == {"FINISHED"}
assert warp()["strokes"] == 2
ops.ed.undo()
assert snapshot(layer2, box) == pushed and warp()["strokes"] == 1
ops.ed.redo()
assert warp()["strokes"] == 2

# --- Reconstruct...: amount 0 takes the whole warp back, 1 leaves it ---------------------------------------------------
whole = snapshot(layer2, box)
assert ops.raster.warp_reconstruct(amount="1") == {"FINISHED"}
assert snapshot(layer2, box) == whole
longest = warp()["longest"]
assert ops.raster.warp_reconstruct(amount="0.5") == {"FINISHED"}
assert abs(warp()["longest"] - longest * 0.5) < 0.05, (warp(), longest)
assert ops.raster.warp_reconstruct(amount="0") == {"FINISHED"}
assert snapshot(layer2, box) == original, "Reconstruct to 0 is the picture as painted"
assert warp()["tiles"] == 0

# --- The Reconstruct brush paints the picture back where it goes, by Rate ------------------------------------------
layer3 = fresh()
paint(layer3, 500, 300, 510, 500)
original = snapshot(layer3, box)
assert stroke([(505, 400), (530, 400)], 40) == {"FINISHED"}
assert stroke([(520, 400)], 80, brush="RECONSTRUCT", rate=1, ticks=200) == {"FINISHED"}
assert warp()["longest"] < 0.5, warp()
assert snapshot(layer3, box) == original or max(
    abs(a[3] - b[3]) for a, b in zip(snapshot(layer3, box), original)) < 0.05

# --- Smooth evens the warp out --------------------------------------------------------------------------------------
layer4 = fresh()
paint(layer4, 500, 300, 510, 500)
assert stroke([(505, 400), (530, 400)], 30) == {"FINISHED"}
sharp = warp()["longest"]
assert stroke([(520, 400), (521, 400)], 60, brush="SMOOTH", rate=1, pressure=1, ticks=20) == {"FINISHED"}
assert warp()["longest"] < sharp * 0.9, (warp(), sharp)

# --- Twirl turns: clockwise and counterclockwise go opposite ways ---------------------------------------------------
def twirl_row(other):
    lay = fresh()
    paint(lay, 400, 398, 600, 402)
    assert stroke([(500, 400)], 60, brush="TWIRL", rate=1, ticks=6, other_way=other) == {"FINISHED"}
    # Off to the right of the middle, the line has moved up or down.
    ys = [y for y in range(360, 440) if ink(lay, 530, y)]
    return sum(ys) / len(ys)


cw, ccw = twirl_row(0), twirl_row(1)
assert cw < 399.5 < 400.5 < ccw or ccw < 399.5 < 400.5 < cw, (cw, ccw)
# Clockwise as seen: a line right of the middle turns down the screen (rows grow).
assert cw > ccw, (cw, ccw)
# The header's way is what other_way= defaults to.
oanim.wm.set_raster_sculpt(twirl_ccw=True)
lay = fresh()
oanim.wm.set_raster_sculpt(twirl_ccw=True)
paint(lay, 400, 398, 600, 402)
assert stroke([(500, 400)], 60, brush="TWIRL", rate=1, ticks=6) == {"FINISHED"}
ys = [y for y in range(360, 440) if ink(lay, 530, y)]
assert abs(sum(ys) / len(ys) - ccw) < 0.6


# --- Pinch draws in to the middle, Bloat pushes out -----------------------------------------------------------------
def pinch_column(other):
    lay = fresh()
    paint(lay, 530, 300, 534, 500)
    assert stroke([(500, 400)], 60, brush="PINCH", rate=1, ticks=6, other_way=other) == {"FINISHED"}
    xs = ink_columns(lay, 400, 480, 580)
    return sum(xs) / len(xs)


pinch, bloat = pinch_column(0), pinch_column(1)
assert pinch < 531.5 and bloat > 532.5, (pinch, bloat)

# --- Pushed paint grows the layer ------------------------------------------------------------------------------------
layer5 = fresh()
# The document's pixel column 704 is the first of the layer's tile column 3 (W/2 + 256 = 1216 for 1920 wide).
edge = W // 2 + 2 * 256
paint(layer5, edge - 20, 300, edge - 6, 420)
tiles = {(x, y) for x, y, _ in layer5.raster_tiles}
assert stroke([(edge - 13, 320), (edge + 20, 320)], 40) == {"FINISHED"}
grown = {(x, y) for x, y, _ in layer5.raster_tiles}
assert grown > tiles, (tiles, grown)

# --- Pin Edges holds the work area's edge -------------------------------------------------------------------------------
def edge_moved(pin):
    lay = fresh()
    paint(lay, 0, 300, 4, 500)
    stroke([(2, 400), (30, 400)], 40, pin=pin)
    return not ink(lay, 0, 400)


assert not edge_moved(1), "Pin Edges keeps the frame's edge where it is"
assert edge_moved(0)


# With a selection Pin Edges holds its box's edges instead (Liquify's way): the box's left side keeps its paint.
def box_edge_moved(pin):
    lay = fresh()
    assert ops.raster.select_box(x="300", y="0", width="400", height="1080", mode="NEW") == {"FINISHED"}
    paint(lay, 300, 300, 304, 500)
    stroke([(302, 400), (330, 400)], 40, pin=pin)
    moved = not ink(lay, 300, 400)
    ops.raster.select_none()
    return moved


assert not box_edge_moved(1), "Pin Edges keeps the selection box's edge where it is"
assert box_edge_moved(0)

# --- The raster selection holds what is outside it ------------------------------------------------------------------
layer6 = fresh()
paint(layer6, 500, 300, 510, 500)
original = snapshot(layer6, box)
# Pin Edges off: with it on, the selection box's edge alone would fade the brush out past the box, so these would hold
# with the selection's own pixels never read.
assert ops.raster.select_box(x="0", y="0", width="100", height="100", mode="NEW") == {"FINISHED"}
assert stroke([(505, 400), (530, 400)], 40, pin=0) == {"CANCELLED"}, "nothing selected under the brush: nothing moves"
assert snapshot(layer6, box) == original
assert ops.raster.select_box(x="0", y="0", width="505", height="1080", mode="NEW") == {"FINISHED"}
assert stroke([(500, 400), (530, 400)], 40, pin=0) == {"FINISHED"}
assert ink(layer6, 508, 400), "the half outside the selection stays"
ops.raster.select_none()

# --- Apply lets go of the field; any other change applies it first --------------------------------------------------
layer7 = fresh()
paint(layer7, 500, 300, 510, 500)
assert stroke([(505, 400), (530, 400)], 40) == {"FINISHED"}
shown = snapshot(layer7, box)
assert ops.raster.warp_apply() == {"FINISHED"}
assert warp() is None and snapshot(layer7, box) == shown
ops.ed.undo()
assert warp() is not None and warp()["strokes"] == 1
assert ops.layer.new_raster() == {"FINISHED"}
assert warp() is None, "another change applies the warp first"
ops.ed.undo()
assert warp() is not None
# A stroke after Apply starts a new warp from the pixels as they are.
assert ops.raster.warp_apply() == {"FINISHED"}
assert stroke([(530, 360), (530, 330)], 30) == {"FINISHED"}
assert warp()["strokes"] == 1
assert ops.raster.warp_restore() == {"FINISHED"}
assert snapshot(layer7, box) == shown, "Restore All goes back to what was applied, not before it"

# --- Nothing to move: a click with Push, and the setup frame only ---------------------------------------------------
layer8 = fresh()
paint(layer8, 500, 300, 510, 500)
assert stroke([(505, 400)], 40, brush="PUSH") == {"CANCELLED"}
assert warp() is None
assert stroke([(505, 400), (530, 400)], 40, brush="NOPE") == {"CANCELLED"}
oanim.data.document.frame_current = 5
assert stroke([(505, 400), (530, 400)], 40) == {"CANCELLED"}
oanim.data.document.frame_current = 0

# --- The Falloff: Proportional Editing's curves, how the strength fades toward the brush's edge ------------------------
def pushed_at(falloff, y):
    """How far right a Push 30 pixels along, radius 40, carries a stripe's left side `y - 400` pixels off its middle."""
    layer = fresh()
    paint(layer, 500, 300, 510, 500)
    oanim.wm.set_raster_sculpt(falloff=falloff)
    assert stroke([(505 + i, 400) for i in range(0, 31, 3)], 40) == {"FINISHED"}
    return min(ink_columns(layer, y, 450, 600)) - 500


constant, sharp, smooth = pushed_at("CONSTANT", 428), pushed_at("SHARP", 428), pushed_at("SMOOTH", 428)
assert constant > smooth > sharp, (constant, smooth, sharp)
assert sharp <= 4 and constant >= 25, ("Constant pushes near the edge as in the middle, Sharp barely", constant, sharp)
assert pushed_at("CONSTANT", 400) == constant == 30, "Constant: the whole brush keeps up with the pen at 100%"
layer = fresh()
paint(layer, 500, 300, 510, 500)
assert stroke([(505, 400), (530, 400)], 40, falloff="RANDOM") == {"CANCELLED"}, "no Random: it would tear the picture"
assert stroke([(505, 400), (530, 400)], 40, falloff="NOPE") == {"CANCELLED"}
assert warp() is None
assert stroke([(505, 400), (530, 400)], 40, falloff="CONSTANT") == {"FINISHED"}

# --- Apply and Cancel (raster.sculpt_finish, Enter) write or drop the warp and leave Sculpt ------------------------
layer9 = fresh()
paint(layer9, 500, 300, 510, 500)
before = snapshot(layer9, box)
assert ops.wm.tool_sculpt() == {"FINISHED"}
assert stroke([(505, 400), (530, 400)], 40) == {"FINISHED"}
warped = snapshot(layer9, box)
assert ops.raster.sculpt_finish(cancel="1") == {"FINISHED"}
assert warp() is None and snapshot(layer9, box) == before, "Cancel drops the warp"
assert stroke([(505, 400), (530, 400)], 40) == {"FINISHED"}
assert ops.raster.sculpt_finish() == {"FINISHED"}
assert warp() is None and snapshot(layer9, box) == warped, "Apply keeps the warp in the pixels"

# Enter on a raster layer with Sculpt in use, through the keymap: applied and back to the select tools.
assert ops.wm.tool_sculpt() == {"FINISHED"} and oanim.wm.tool() == "SCULPT", oanim.wm.tool()
assert stroke([(530, 360), (530, 330)], 30) == {"FINISHED"}
oanim.wm.event_simulate("RET", area="Viewport")
assert warp() is None, "Enter applies the warp"
assert oanim.wm.tool() == "SELECT", ("Enter leaves Sculpt", oanim.wm.tool())
# With nothing warped, Cancel still leaves Sculpt.
assert ops.wm.tool_sculpt() == {"FINISHED"}
assert ops.raster.sculpt_finish(cancel="1") == {"FINISHED"} and oanim.wm.tool() == "SELECT"

# --- The settings ---------------------------------------------------------------------------------------------------
oanim.wm.set_raster_sculpt(brush="PINCH", falloff="SHARP", rate=-1)
s = oanim.wm.raster_sculpt_settings()
assert s["brush"] == "PINCH" and s["falloff"] == "SHARP" and s["rate"] == 0.0, s
for bad in ("RANDOM", "NOPE"):
    try:
        oanim.wm.set_raster_sculpt(falloff=bad)
        raise AssertionError("falloff %s taken" % bad)
    except ValueError:
        pass
try:
    oanim.wm.set_raster_sculpt(nope=1)
    raise AssertionError("unknown setting taken")
except KeyError:
    pass

print("test_raster_sculpt: OK")
