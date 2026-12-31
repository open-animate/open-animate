"""The Draw tool's Fill Bucket (draw.fill_bucket): a flood stopped by near-solid pixels,
Close Gaps shutting a gap in the line art (the fill carrying on smoothly through it, not leaking), Tolerance (higher
filling more, each sample its own), the fill
going in behind half-transparent paint, This Layer / Line Art Layers, a raster layer's paint and a vector layer's
traced fill shape under its lines, the setup frame only, and one undo step.

Run with:  OpenAnimate --background --python tests/test_fill_bucket.py
"""

import _oanim
import oanim

ops = oanim.ops
doc = oanim.data.document
W, H = doc.width, doc.height
PS = 2.0 / H
RED = (1.0, 0.0, 0.0, 1.0)
INK = (0.1, 0.1, 0.1, 1.0)


def fresh():
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    oanim.wm.set_draw(line_color=RED, fill_color=RED)
    return oanim.data.layers.active


def paint(layer, x0, y0, x1, y1, color=INK):
    """The document's pixels [x0, x1) x [y0, y1), rows down."""
    _oanim.layer_raster_fill(layer.id, x0 - W // 2, H // 2 - y1, x1 - W // 2, H // 2 - y0, *color)


def pixel(layer, x, y):
    return layer.raster_pixel((x + 0.5 - W / 2) * PS, (H / 2 - y - 0.5) * PS)


def near(a, b, by=0.02):
    return all(abs(u - v) <= by for u, v in zip(a, b))


def ring(layer, gap):
    """A square of line art from (400, 300) to (600, 500), 6 pixels thick, its right side open `gap` pixels at its
    middle."""
    paint(layer, 400, 300, 600, 306)
    paint(layer, 400, 494, 600, 500)
    paint(layer, 400, 300, 406, 500)
    paint(layer, 594, 300, 600, 400 - gap // 2)
    paint(layer, 594, 400 + (gap - gap // 2), 600, 500)


def bucket(x, y, **kw):
    args = {"x": str(x), "y": str(y)}
    args.update({k: str(v) for k, v in kw.items()})
    return ops.draw.fill_bucket(**args)


# --- This Layer at first: no Sample given, a ring on the layer itself holds the fill (no layer is marked Line Art) ------
layer = fresh()
ring(layer, 0)
assert bucket(500, 400) == {"FINISHED"}
assert near(pixel(layer, 500, 400), RED) and pixel(layer, 700, 400)[3] == 0.0, "read from this layer"
ops.ed.undo()

# --- A closed ring fills inside only --------------------------------------------------------------------------------
layer = fresh()
ring(layer, 0)
assert bucket(500, 400, sample="ACTIVE") == {"FINISHED"}
assert near(pixel(layer, 500, 400), RED), "inside is filled"
assert near(pixel(layer, 403, 400), INK), "the line stays"
assert pixel(layer, 700, 400)[3] == 0.0, "outside isn't"
assert near(pixel(layer, 405, 310), INK), "the line's pixels next to the fill are the line's"

# One undo step takes it away (the ring, painted with no undo step of its own, goes with it).
ops.ed.undo()
assert pixel(layer, 500, 400)[3] == 0.0

# --- A gap: no Close Gaps leaks; Close Gaps shuts it ----------------------------------------------------------------
layer = fresh()
ring(layer, 8)
assert bucket(500, 400, sample="ACTIVE", close_gaps=0) == {"FINISHED"}
assert near(pixel(layer, 700, 400), RED), "with no Close Gaps the fill runs out through the gap"
layer = fresh()
ring(layer, 8)
assert bucket(500, 400, sample="ACTIVE", close_gaps=12) == {"FINISHED"}
assert near(pixel(layer, 500, 400), RED), "inside is filled"
assert pixel(layer, 700, 400)[3] == 0.0, "the gap is shut: nothing past it"
assert pixel(layer, 620, 400)[3] == 0.0, "nothing bulges out of the gap"
assert near(pixel(layer, 596, 400), RED), "the fill carries on through the gap, as wide as the line"

# A gap wider than Close Gaps stays open.
layer = fresh()
ring(layer, 8)
assert bucket(500, 400, sample="ACTIVE", close_gaps=4) == {"FINISHED"}
assert near(pixel(layer, 700, 400), RED), "a gap wider than Close Gaps is left open"

# --- Line Art Layers: the line art on its own layer, the fill on another ---------------------------------------------
layer = fresh()
ring(layer, 8)
layer.line_art = True
layer.name = "Lines"
assert ops.layer.new_raster() == {"FINISHED"}
colour = oanim.data.layers.active
assert bucket(500, 400, sample="LINE_ART", close_gaps=12) == {"FINISHED"}
assert near(pixel(colour, 500, 400), RED), "filled on the active layer"
assert pixel(colour, 700, 400)[3] == 0.0, "held in by the other layer's lines"
assert near(pixel(colour, 407, 400), RED), "the fill runs on under the line's edge (no pale rim)"
assert pixel(layer, 500, 400)[3] == 0.0, "the line art's layer is left as it was"

# Nothing on the line itself to fill.
assert bucket(402, 400, sample="LINE_ART") == {"CANCELLED"}
# A fill that comes to nothing once kept inside the selection is cancelled too, not a faint fill and an empty step:
# the ring's inside (to 596) only meets the soft fringe of a feathered selection right of it (from 600), all of it
# under half selected. (A selection it misses entirely leaves no mask at all; this one leaves a mask of nothing.)
layer = fresh()
ring(layer, 0)
assert ops.raster.select_box(x="600", y="300", width="100", height="200", mode="NEW", circle="0") == {"FINISHED"}
assert ops.raster.select_feather(radius="20") == {"FINISHED"}
assert bucket(500, 400, sample="ACTIVE") == {"CANCELLED"}, "nothing of the area is more than half in the selection"
assert pixel(layer, 590, 400)[3] == 0.0 and pixel(layer, 500, 400)[3] == 0.0
ops.raster.select_none()

# --- Where the camera looks, off the document's frame: the line art there holds the fill ------------------------------
for by in (0, 5200):
    layer = fresh()
    assert ops.layer.new() == {"FINISHED"}
    lines = oanim.data.layers.active
    lines.add_curve([((x + by - W / 2) * PS, (H / 2 - y) * PS) for x, y in ((400, 300), (600, 300), (600, 500), (400, 500))],
                    closed=True, fill=False)
    lines.line_art = True
    ops.layer.select_none()
    oanim.data.layers.active = layer
    if by:
        assert bucket(500 + by, 400, sample="LINE_ART", close_gaps=0) == {"CANCELLED"}, "nothing is read that far off"
    oanim.data.camera.location_x = by * PS
    assert bucket(500 + by, 400, sample="LINE_ART", close_gaps=0) == {"FINISHED"}, by
    assert near(pixel(layer, 500 + by, 400), RED) and pixel(layer, 700 + by, 400)[3] == 0.0, by

# --- Slanted sides, closed: no Close Gaps takes the strips beside them for a leak and cuts a corner off ----------------
SLANTS = [(690, 564), (939, 300), (1200, 513), (985, 716)]
layer = fresh()
for i, (x, y) in enumerate(SLANTS):
    x1, y1 = SLANTS[(i + 1) % 4]
    for k in range(401):
        px, py = round(x + (x1 - x) * k / 400), round(y + (y1 - y) * k / 400)
        paint(layer, px - 4, py - 4, px + 4, py + 4)
layer.line_art = True
corners = [(710, 562), (939, 322), (1180, 514), (985, 698)]
for gaps in (0, 12, 20, 30, 40):
    assert ops.layer.new_raster() == {"FINISHED"}
    colour = oanim.data.layers.active
    assert bucket(960, 540, sample="LINE_ART", close_gaps=gaps) == {"FINISHED"}
    for at in corners:
        assert near(pixel(colour, *at), RED), ("Close Gaps", gaps, "leaves the corner at", at)
    assert pixel(colour, 700, 320)[3] == 0.0
# Nor does it get through a slanted line a pixel thin.
layer = fresh()
ring(layer, 0)
for i in range(188):
    paint(layer, 406 + i, 306 + i, 407 + i, 307 + i)
assert bucket(450, 450, sample="ACTIVE", close_gaps=40) == {"FINISHED"}
for i in range(4, 184, 7):  # (Right into the sharp corners too.)
    assert near(pixel(layer, 404 + i, 306 + i), RED) and pixel(layer, 408 + i, 306 + i)[3] == 0.0, i
# A small place past a gap widens again, unlike a corner: it stays empty.
layer = fresh()
ring(layer, 10)
for box in ((600, 380, 624, 384), (600, 416, 624, 420), (620, 380, 624, 420)):
    paint(layer, *box)
assert bucket(450, 450, sample="ACTIVE", close_gaps=40) == {"FINISHED"}
assert near(pixel(layer, 408, 308), RED) and pixel(layer, 610, 400)[3] == 0.0

# --- Behind half-transparent paint -----------------------------------------------------------------------------------
layer = fresh()
ring(layer, 0)
paint(layer, 480, 380, 520, 420, (0.0, 0.0, 1.0, 0.5))  # blue at half
assert bucket(450, 350, sample="ACTIVE", tolerance=12) == {"FINISHED"}
r, g, b, a = pixel(layer, 500, 400)
assert near((r, g, b, a), (0.5, 0.0, 0.5, 1.0)), "the soft paint stays over the fill, which shows through it: %s" % ((r, g, b, a),)

# --- The setup frame only ---------------------------------------------------------------------------------------------
layer = fresh()
ring(layer, 0)
doc.frame_current = 5
assert bucket(500, 400, sample="ACTIVE") == {"CANCELLED"}
doc.frame_current = 0

# --- A vector layer: a traced fill shape under its lines ---------------------------------------------------------------
layer = fresh()
ring(layer, 8)
layer.line_art = True
assert ops.layer.new() == {"FINISHED"}
vec = oanim.data.layers.active
assert vec.type == "VECTOR", vec.type
assert bucket(500, 400, sample="LINE_ART", close_gaps=12) == {"FINISHED"}
shapes = vec.shapes
assert len(shapes) == 1, "one filled shape: %d" % len(shapes)

# --- Tolerance: higher fills more, read either way --------------------------------------------------------------------
# From the Line Art layers: a faint line (half opaque) stops a fill whose Tolerance is under its opacity; at the 88 it
# starts at, only lines past 88% opaque stop it, so the faint one is filled over.
def ring_faint(layer):
    for box in ((400, 300, 600, 306), (400, 494, 600, 500), (400, 300, 406, 500), (594, 300, 600, 500)):
        paint(layer, *box, color=(0.1, 0.1, 0.1, 0.5))


for tol, leaks in ((40, False), (88, True)):
    lines = fresh()
    ring_faint(lines)
    lines.line_art = True
    assert ops.layer.new_raster() == {"FINISHED"}
    colour = oanim.data.layers.active
    assert bucket(500, 400, sample="LINE_ART", tolerance=tol, close_gaps=0) == {"FINISHED"}
    assert near(pixel(colour, 500, 400), RED)
    assert (pixel(colour, 700, 400)[3] > 0.5) == leaks, "Line Art Tolerance %d: a half-opaque line %s" % (
        tol, "is filled over" if leaks else "holds the fill")

# By colour: a solid light grey ring on white is 20% from the white clicked; Tolerance 12 stops at it, 30 fills over.
WHITE = (1.0, 1.0, 1.0, 1.0)


def grey_ring():
    layer = fresh()
    paint(layer, 0, 0, W, H, WHITE)
    for box in ((400, 300, 600, 306), (400, 494, 600, 500), (400, 300, 406, 500), (594, 300, 600, 500)):
        paint(layer, *box, color=(0.8, 0.8, 0.8, 1.0))
    return layer


for tol, leaks in ((12, False), (30, True)):
    layer = grey_ring()
    assert bucket(500, 400, sample="ACTIVE", tolerance=tol, close_gaps=0) == {"FINISHED"}
    assert near(pixel(layer, 500, 400), RED)
    assert near(pixel(layer, 700, 400), RED if leaks else WHITE), "colour Tolerance %d: %s" % (tol, pixel(layer, 700, 400))

# Each sample keeps its own Tolerance: a Line Art fill at 95 leaves the colour one at 12.
layer = grey_ring()
assert bucket(500, 400, sample="ACTIVE", tolerance=12, close_gaps=0) == {"FINISHED"}
lines = fresh()
ring(lines, 0)
lines.line_art = True
assert ops.layer.new_raster() == {"FINISHED"}
assert bucket(500, 400, sample="LINE_ART", tolerance=95) == {"FINISHED"}
layer = grey_ring()
assert bucket(500, 400, sample="ACTIVE") == {"FINISHED"}
assert near(pixel(layer, 700, 400), WHITE), "the colour Tolerance is still 12, not the Line Art one"
# A Line Art fill with none given is at 95 still (a 90% line is filled over), and at 0 any paint stops it.
lines = fresh()
for box in ((400, 300, 600, 306), (400, 494, 600, 500), (400, 300, 406, 500), (594, 300, 600, 500)):
    paint(lines, *box, color=(0.1, 0.1, 0.1, 0.9))
lines.line_art = True
assert ops.layer.new_raster() == {"FINISHED"}
colour = oanim.data.layers.active
assert bucket(500, 400, sample="LINE_ART") == {"FINISHED"}
assert pixel(colour, 700, 400)[3] > 0.5, "Line Art Tolerance 95 kept: a 90% line is filled over"
assert bucket(402, 400, sample="LINE_ART", tolerance=0) == {"CANCELLED"}, "at 0 the line itself is a wall"

print("test_fill_bucket: ok")
