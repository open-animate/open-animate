"""The Fill Bucket on a vector layer filled from vector line art (data/vector_fill.hh):
the lines' curves are read, not their pixels; the fill shape is made of copies of the curves, with points of its own
(no two shapes share points), posing with the lines by their bone weights; gaps within
Close Gaps are shut by bridges from an open end's ink to the nearest ink (another end, or a line's side), the fill
carried out to the ink's outer edge; a line closed inside the area is a hole; one undo step.

Run with:  OpenAnimate --background --python tests/test_fill_bucket_vector.py
"""

import _oanim
import oanim

ops = oanim.ops
doc = oanim.data.document
W, H = doc.width, doc.height
PS = 2.0 / H
LW = 0.01  # the lines' width, document units (about 5 pixels)
RED = (1.0, 0.0, 0.0, 1.0)


def fresh():
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new() == {"FINISHED"}
    oanim.wm.set_draw(line_color=(0.1, 0.1, 0.1, 1.0), fill_color=RED, line_width=LW)
    return oanim.data.layers.active


def bucket(u, v, **kw):
    """A click at (u, v), document units."""
    args = {"x": str(int(u / PS + W / 2)), "y": str(int(H / 2 - v / PS))}
    args.update({k: str(v) for k, v in kw.items()})
    return ops.draw.fill_bucket(**args)


def line(layer, pts, closed=False):
    """A line through `pts`, sharp at each point."""
    before = layer.point_count
    layer.add_curve(pts, closed=closed)
    layer.select_points(range(layer.point_count), False)
    layer.select_points(range(before, layer.point_count))
    assert ops.mesh.peak() == {"FINISHED"}
    layer.select_points(range(layer.point_count), False)


def square(layer, x0, y0, x1, y1):
    line(layer, [(x0, y0), (x1, y0), (x1, y1), (x0, y1)], closed=True)


def shape_points(layer, i):
    return {p for c in layer.shapes[i][1] for p in layer.curve_points(c)}


def no_shared_points(layer):
    """Every point is one shape's only."""
    seen = {}
    for i in range(len(layer.shapes)):
        for p in shape_points(layer, i):
            assert p not in seen, "point %d is in shapes %d and %d" % (p, seen[p], i)
            seen[p] = i


def fill_index(layer):
    for i in range(len(layer.shapes)):
        st = layer.shape_style(i)
        if st["has_fill"] and not st["has_outline"]:
            return i
    return -1


# --- A closed line on the layer itself: the fill copies its segments, with points of its own -----------------------
layer = fresh()
square(layer, -0.3, -0.3, 0.3, 0.3)
assert bucket(0.0, 0.0, sample="ACTIVE", close_gaps=0) == {"FINISHED"}
made = _oanim.vector_fill_last()
assert made == {"copied": 4, "bridges": 0, "holes": 0}, made
no_shared_points(layer)
assert len(layer.shapes) == 2
f = fill_index(layer)
assert f == 0, "the fill goes at the back: %d" % f
assert layer.shape_style(f)["fill"][:3] == RED[:3], layer.shape_style(f)["fill"]
assert layer.shape_contains(f, (0.0, 0.0)) and layer.shape_contains(f, (0.29, 0.29))
assert not layer.shape_contains(f, (0.31, 0.0))
points = layer.point_count
assert points == 8, "four points of the fill's own: %d" % points
fill_pts = sorted(shape_points(layer, f))
line_pts = sorted(shape_points(layer, 1))
assert fill_pts == [4, 5, 6, 7] and line_pts == [0, 1, 2, 3], (fill_pts, line_pts)
# Exactly on the line's corners, and a corner of the line moved by hand leaves the fill where it was.
for a, b in zip(line_pts, fill_pts):
    pa, pb = layer.points[a], layer.points[b]
    assert abs(pa[0] - pb[0]) < 1e-6 and abs(pa[1] - pb[1]) < 1e-6, (pa, pb)
layer.set_point(2, (0.5, 0.5))
assert not layer.shape_contains(f, (0.4, 0.4)), "the fill has points of its own"
layer.set_point(2, (0.3, 0.3))
ops.ed.undo()
assert len(layer.shapes) == 1, "one undo step takes the fill away: %d" % len(layer.shapes)

# --- Clicking outside every line fills nothing --------------------------------------------------------------------
assert bucket(0.6, 0.0, sample="ACTIVE", close_gaps=40) == {"CANCELLED"}

# --- A gap: shut only within Close Gaps, by a bridge, the fill out to the ink's outer edge -----------------------------
layer = fresh()
GAP = 10 * PS  # ink edge to ink edge
half = LW / 2
# Round from the right side's lower part, ending above, a gap between the ends' ink.
y_end = GAP / 2 + half
line(layer, [(0.3, y_end), (0.3, 0.3), (-0.3, 0.3), (-0.3, -0.3), (0.3, -0.3), (0.3, -y_end)])
assert bucket(0.0, 0.0, sample="ACTIVE", close_gaps=4) == {"CANCELLED"}, "a gap wider than Close Gaps stays open"
assert len(layer.shapes) == 1
assert bucket(0.0, 0.0, sample="ACTIVE", close_gaps=14) == {"FINISHED"}
made = _oanim.vector_fill_last()
assert made["bridges"] == 1 and made["copied"] >= 5, made
no_shared_points(layer)
f = fill_index(layer)
assert layer.shape_contains(f, (0.0, 0.0))
assert layer.shape_contains(f, (0.3 + half * 0.6, 0.0)), "the fill reaches the ink's outer edge through the gap"
assert not layer.shape_contains(f, (0.3 + half * 3.0, 0.0)), "and no further"
assert not layer.shape_contains(f, (0.5, 0.0))

# --- Lines crossing: the parts between the crossings are copied ---------------------------------------------------
layer = fresh()
line(layer, [(-0.5, -0.2), (0.5, -0.2)])
line(layer, [(-0.5, 0.2), (0.5, 0.2)])
line(layer, [(-0.2, -0.5), (-0.2, 0.5)])
line(layer, [(0.2, -0.5), (0.2, 0.5)])
assert bucket(0.0, 0.0, sample="ACTIVE", close_gaps=0) == {"FINISHED"}
made = _oanim.vector_fill_last()
assert made["copied"] >= 4 and made["bridges"] == 0, made
no_shared_points(layer)
f = fill_index(layer)
assert layer.shape_contains(f, (0.0, 0.0)) and layer.shape_contains(f, (0.19, 0.19))
assert not layer.shape_contains(f, (0.25, 0.0)) and not layer.shape_contains(f, (0.0, -0.3))

# --- A T: open ends stopping short of a line's side are bridged to it -------------------------------------------------
layer = fresh()
line(layer, [(-0.5, 0.3), (0.5, 0.3)])
top = 0.3 - half - 6 * PS - half
line(layer, [(-0.3, top), (-0.3, -0.3), (0.3, -0.3), (0.3, top)])
assert bucket(0.0, 0.0, sample="ACTIVE", close_gaps=10) == {"FINISHED"}
made = _oanim.vector_fill_last()
assert made["bridges"] == 2, made
no_shared_points(layer)
f = fill_index(layer)
assert layer.shape_contains(f, (0.0, 0.0)) and layer.shape_contains(f, (0.0, 0.28))
assert not layer.shape_contains(f, (0.0, 0.35)) and not layer.shape_contains(f, (0.4, 0.0))

# --- A line beginning on the inside edge of a closed one, their ink touching: the area is closed ------------------------
for k in range(12):
    for x in (0.0, 0.05, 0.12):
        art = fresh()
        oanim.wm.set_draw(line_width=0.03)
        art.add_primitive("CIRCLE", [(-0.4, -0.4), (0.4, 0.4)], fill=False)
        top = (0.16 - x * x) ** 0.5
        art.add_curve([(x, top - 0.03 * (0.55 + 0.45 * k / 12)), (x - 0.1, -0.6)], closed=False, fill=False)
        assert bucket(0.25, 0.0, sample="ACTIVE", close_gaps=0) == {"FINISHED"}, (k, x)

# --- A line closed inside the area is a hole ------------------------------------------------------------------------
layer = fresh()
square(layer, -0.4, -0.4, 0.4, 0.4)
square(layer, -0.1, -0.1, 0.1, 0.1)
assert bucket(0.25, 0.0, sample="ACTIVE", close_gaps=0) == {"FINISHED"}
made = _oanim.vector_fill_last()
assert made["holes"] == 1 and made["copied"] == 8, made
no_shared_points(layer)
f = fill_index(layer)
assert layer.shape_contains(f, (0.25, 0.0)) and not layer.shape_contains(f, (0.0, 0.0))
assert layer.shape_style(f)["fill_rule"] == "EVEN_ODD"
# Inside the hole: its own area.
assert bucket(0.0, 0.0, sample="ACTIVE", close_gaps=0) == {"FINISHED"}
assert _oanim.vector_fill_last()["holes"] == 0

# --- Another layer's line art: copied into the layer filled -----------------------------------------------------------
layer = fresh()
square(layer, -0.3, -0.3, 0.3, 0.3)
layer.line_art = True
assert ops.layer.new() == {"FINISHED"}
colour = oanim.data.layers.active
assert bucket(0.0, 0.0, sample="LINE_ART", close_gaps=0) == {"FINISHED"}
made = _oanim.vector_fill_last()
assert made["copied"] == 4, made
assert len(layer.shapes) == 1, "the line art is left as it was"
f = fill_index(colour)
assert f == 0 and colour.shape_contains(f, (0.0, 0.0)) and not colour.shape_contains(f, (0.35, 0.0))

# --- In a bone layer: the copied points take the line art's weights, so the fill poses with it -----------------------
ops.wm.read_homefile(confirmed="1")
layers = oanim.data.layers
doc = oanim.data.document
doc.frame_current = 0
oanim.wm.set_draw(line_color=(0.1, 0.1, 0.1, 1.0), fill_color=RED, line_width=LW)
assert ops.layer.new_bone() == {"FINISHED"}
rig = layers.active
assert ops.armature.bone_add(name="Bone", head_x="-0.5", head_y="0", tail_x="0.5", tail_y="0", parent="") == {"FINISHED"}
ops.armature.select_none()


def by_name(name):
    return [l for l in layers.all() if l.name == name][0]


for name in ("Art", "Colour"):
    assert ops.layer.new() == {"FINISHED"}
    layers.active.name = name
    assert ops.layer.move_to_group(group=str(rig.id)) == {"FINISHED"}
art = by_name("Art")
layers.active = art
square(art, -0.3, -0.3, 0.3, 0.3)
art.line_art = True
art.edit_with_bones = True
layers.active = art
assert ops.weight.automatic() == {"FINISHED"}
art_weights = sorted(tuple(sorted(dict(w).items())) for w in art.weights)
assert all(art_weights), art_weights
layers.active = by_name("Colour")
assert bucket(0.0, 0.0, sample="LINE_ART", close_gaps=0) == {"FINISHED"}
colour = by_name("Colour")
got = sorted(tuple(sorted(dict(w).items())) for w in colour.weights)
assert got == art_weights, (got, art_weights)

# --- The setup frame only -------------------------------------------------------------------------------------------
doc.frame_current = 5
assert bucket(0.0, 0.0, sample="LINE_ART", close_gaps=0) == {"CANCELLED"}
doc.frame_current = 0

print("test_fill_bucket_vector: ok")
