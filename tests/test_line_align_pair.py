"""A line placed Inside or Outside and the same line on the setup frame (a brushed line's stamps are laid out on it) are
placed together, cut alike (anim/line_align.cc, drawing_lines_align_pair). Each drawing's runs (with Auto Scale's search
for room) and its own cuts are worked out once, read both for the cuts and for the move, and the two drawings side by
side: on a test rig that took the hair's line placement from 13 to 9 ms and the lashes' from 9 to 5.5, a frame's
slowest drawings. What they make must be what working it out a step at a time makes, to the bit: where the two
drawings' cuts merge (the setup line's own among them, so not worked out again) and where they don't (a deform's
added points on the frame shown only: the setup line then keeps its own cuts).
"""

import oanim
from oanim import _oanim

ops = oanim.ops

ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document
doc.frame_current = 0
TOLERANCE = 0.25 * 2.0 / doc.height


def check(layer, label, merged):
    r = _oanim.line_align_pair_check(layer._id, TOLERANCE)
    assert r["curves"] > 0 and r["setup_curves"] > 0, (label, "its lines were placed", r)
    assert r["shown"], (label, "the line shown as worked out a step at a time", r)
    assert r["setup"], (label, "the setup line as worked out a step at a time", r)
    if merged is not None:
        assert any(r["merged"]) == merged, (label, "cuts merged" if merged else "cuts kept apart", r["merged"])
    return r


# --- A box and a ring (a shape with a hole: two runs), Inside and Outside, bent on frame 5 ---------------------------
L = oanim.data.layers.active
assert L.add_primitive("BOX", [(-0.9, -0.4), (-0.2, 0.4)], fill=True)
assert L.add_primitive("CIRCLE", [(0.1, -0.45), (0.9, 0.45)], fill=True)
assert L.add_primitive("CIRCLE", [(0.3, -0.2), (0.7, 0.2)], fill=True)
L.set_shape_style(0, line_width=0.12, line_align="INSIDE")
L.set_shape_style(1, line_width=0.08, line_align="OUTSIDE")
L.set_shape_style(2, line_width=0.08, line_align="INSIDE")
check(L, "setup frame", True)
doc.auto_key = True
doc.frame_current = 5
x, y = L.shown()[0][1]
L.set_point(1, (x + 0.12, y + 0.2))
doc.frame_current = 0
rest = L.shown()[0][1]
doc.frame_current = 5
assert L.shown()[0][1] != rest, "keyed on frame 5"
r = check(L, "bent", True)
# Three shapes, each placed: their cuts merged with the setup line's.
assert r["merged"].count(True) == 3, r["merged"]

# --- Bent by a Cage Deform, which adds points where a bent segment would stray: the line shown has more pieces than its
# setup line (deforms aren't in the setup drawing), so the two drawings' cuts can't merge and the setup line keeps its own.
# (Curved, so its own cuts differ from the line shown's: a box's straight sides need none.)
assert ops.layer.new() == {"FINISHED"}
cage = oanim.data.layers.active
cage.add_curve([(-1, -0.9), (1.0, -1.0), (0.9, 1.0), (-1.0, 0.95)], closed=True, fill=True)
assert ops.layer.new() == {"FINISHED"}
art = oanim.data.layers.active
assert art.add_primitive("CIRCLE", [(-0.5, -0.4), (0.5, 0.45)], fill=True)
art.set_shape_style(0, line_width=0.1, line_align="INSIDE")
assert ops.object.modifier_add(type="CAGE_DEFORM") == {"FINISHED"}
art.modifier_set(0, layer=cage.name, shape=cage.shapes[0][0], cage_method="OUTLINE", precision=0.002,
                 resample_self=False)
oanim.data.layers.active = cage
x, y = cage.shown()[0][1]
cage.set_point(0, (x - 0.35, y + 0.25))
oanim.data.layers.active = art
assert len(art.evaluated()[0]) > len(art.points), "the bend added points"
check(art, "bent by a cage", False)

# --- The same, its points' widths uneven: the setup line's pieces need cuts of their own (a width's kink), which the line
# shown's cuts, on other pieces, don't hold. Kept apart, the setup line works its own out and adds the shown's to them.
ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document
doc.frame_current = 0
assert ops.layer.new() == {"FINISHED"}
cage = oanim.data.layers.active
cage.add_curve([(-1, -0.9), (1.0, -1.0), (0.9, 1.0), (-1.0, 0.95)], closed=True, fill=True)
assert ops.layer.new() == {"FINISHED"}
art = oanim.data.layers.active
assert art.add_primitive("CIRCLE", [(-0.5, -0.4), (0.5, 0.45)], fill=True)
art.set_shape_style(0, line_width=0.12, line_align="INSIDE")
n = len(art.points)
for i in range(n):
    art.select_points(range(n), False)
    art.select_points([i])
    art.mean_radius = (0.15, 2.0, 0.6, 1.6, 0.3, 1.2, 0.8, 1.9)[i % 8]
art.select_points(range(n))
assert ops.object.modifier_add(type="CAGE_DEFORM") == {"FINISHED"}
art.modifier_set(0, layer=cage.name, shape=cage.shapes[0][0], cage_method="OUTLINE", precision=0.002,
                 resample_self=False)
doc.auto_key = True
doc.frame_current = 5
oanim.data.layers.active = cage
x, y = cage.shown()[0][1]
cage.set_point(0, (x - 0.35, y + 0.25))
oanim.data.layers.active = art
assert len(art.evaluated()[0]) > len(art.points), "the bend added points"
check(art, "uneven widths bent by a cage", False)
print("line align pair ok")
