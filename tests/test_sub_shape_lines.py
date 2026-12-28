"""Sub shape lines (Shape::use_parent_line, anim/shape_tree.cc): a sub shape's edges in the result take its parent's line
(Use Parent Line, on by default) or, with it off, its own Outline, line colour, width and brush, the roundings beside
them too; the fill is always the parent's. Where the look changes the two lines meet flush (each run ends flat there),
and the whole loop is placed by the root's Line Placement. Saved; Apply bakes the edges with the parent's line and
says so; a reference can change a sub shape's line.

Run with:  OpenAnimate --background --python tests/test_sub_shape_lines.py
"""

import math
import os
import tempfile

import _oanim
import oanim

ops, L, wm = oanim.ops, oanim.data.layers, oanim.wm
RED = (1.0, 0.0, 0.0, 1.0)
CENTER, RADIUS = (1.05, 0.5), 0.4


def scene():
    """A filled square (shape 0) and over its right edge a filled circle round (1.05, 0.5), radius 0.4 (shape 1), under
    the square as its sub shape (Union)."""
    ops.wm.read_homefile(confirmed="1")
    layer = L.active
    assert layer.add_primitive("BOX", [(0.0, 0.0), (1.0, 1.0)], fill=True)
    assert layer.add_primitive("CIRCLE", [(0.65, 0.1), (1.45, 0.9)], fill=True)
    if layer.shape_runs(0)[0][0][0] != 0:
        circle_id = layer.shape_ids[0]
        ops.mesh.shape_parent_set(shape=str(circle_id), parent=str(layer.shape_ids[1]))
        ops.mesh.shape_parent_set(shape=str(circle_id))
    assert layer.shape_runs(0)[0][0][0] == 0
    ops.mesh.select_none()
    layer.set_shape_style(0, line_width=0.02, line=(0.0, 0.0, 0.0, 1.0))
    layer.set_shape_style(1, line_width=0.04, line=RED)
    ids = layer.shape_ids
    assert ops.mesh.shape_parent_set(shape=str(ids[1]), parent=str(ids[0])) == {'FINISHED'}
    return layer


def on_circle(p, eps=2e-3, radius=RADIUS):
    return abs(math.hypot(p[0] - CENTER[0], p[1] - CENTER[1]) - radius) < eps


def on_square(p, eps=2e-3, inset=0.0):
    x, y = p
    lo, hi = inset, 1.0 - inset
    return (min(abs(x - lo), abs(x - hi)) < eps and lo - eps <= y <= hi + eps) or \
           (min(abs(y - lo), abs(y - hi)) < eps and lo - eps <= x <= hi + eps)


def points(runs):
    return [p for r in runs for p in r["points"]]


# --- Use Parent Line, as every sub shape was: the parent's line all round, the sub shape draws nothing ---------------
layer = scene()
assert layer.shape_style(1)["use_parent_line"] is True, "on by default"
root, sub = layer.evaluated_line_runs(0), layer.evaluated_line_runs(1)
assert root["fill"] and len(root["runs"]) == 1 and root["runs"][0]["closed"], root
assert sub["runs"] == [] and not sub["fill"], sub

# --- Off: the sub shape's edges take its own line, flush with the parent's; the fill still the parent's --------------
layer.set_shape_style(1, use_parent_line=False)
assert layer.shape_style(1)["use_parent_line"] is False
root, sub = layer.evaluated_line_runs(0), layer.evaluated_line_runs(1)
assert root["fill"] and not sub["fill"], ("the fill is the parent's alone", root["fill"], sub["fill"])
assert len(sub["runs"]) == 1 and len(root["runs"]) == 1, (len(root["runs"]), len(sub["runs"]))
arc, rest = sub["runs"][0], root["runs"][0]
assert arc["line"] == RED and abs(arc["width"] - 0.04) < 1e-6, ("its own colour and width", arc["line"], arc["width"])
assert rest["line"] == (0.0, 0.0, 0.0, 1.0) and abs(rest["width"] - 0.02) < 1e-6
assert all(on_circle(p) for p in arc["points"]), ("its line along its own edges", arc["points"])
assert all(p[0] > 1.0 - 1e-3 for p in arc["points"]), "only where it is outside the square"
assert all(on_square(p) for p in rest["points"]), ("the parent's along the rest", rest["points"])
assert not any(p[0] > 1.0 + 1e-3 for p in rest["points"]), "none along the sub shape's edges"
# They meet where the outlines cross, both ending flat there (no round cap poking into the other).
for r in (arc, rest):
    assert r["flat_start"] and r["flat_end"], ("flush where the look changes", r["flat_start"], r["flat_end"])
ends = [arc["points"][0], arc["points"][-1]]
assert all(any(math.dist(e, q) < 1e-4 for q in (rest["points"][0], rest["points"][-1])) for e in ends), \
    ("the runs meet end to end", ends, rest["points"][0], rest["points"][-1])
assert all(abs(e[0] - 1.0) < 1e-3 for e in ends), ("at the crossings", ends)

# Its Outline off: no line along its edges, the parent's still stops there.
layer.set_shape_style(1, has_outline=False)
assert layer.evaluated_line_runs(1)["runs"] == []
rest = layer.evaluated_line_runs(0)["runs"]
assert len(rest) == 1 and not any(p[0] > 1.0 + 1e-3 for p in rest[0]["points"]), "the gap left open"
layer.set_shape_style(1, has_outline=True)

# --- Roundings take the sub shape's line ------------------------------------------------------------------------------
assert ops.mesh.shape_smoothing_set(shape=str(layer.shape_ids[1]), value="0.1") == {'FINISHED'}
arc, rest = layer.evaluated_line_runs(1)["runs"][0], layer.evaluated_line_runs(0)["runs"][0]
assert any(not on_circle(p) for p in arc["points"]), "the sub shape's line runs round the roundings"
assert all(on_square(p) for p in rest["points"]), ("the parent's stays on its own edges", rest["points"])
assert ops.mesh.shape_smoothing_set(shape=str(layer.shape_ids[1]), value="0") == {'FINISHED'}

# --- Placement: the root's, for the whole loop -------------------------------------------------------------------
layer.set_shape_style(0, line_align="INSIDE")
arc, rest = layer.evaluated_line_runs(1)["runs"][0], layer.evaluated_line_runs(0)["runs"][0]
placed_arc, _ = layer.shape_placed(1)
placed_rest, _ = layer.shape_placed(0)
assert all(on_square(p, 3e-3, inset=0.01) for p in placed_rest[0][0] if p[0] < 0.98), "the parent's line inside"
far = [p for p in placed_arc[0][0] if p[0] > 1.1]
assert far and all(on_circle(p, 3e-3, RADIUS - 0.02) for p in far), ("the sub shape's line inside too, by its width", far)
# With no line of its own there, nothing makes room for one: the parent's fill reaches the edge, whichever way it is placed.
layer.set_shape_style(1, has_outline=False)
for way in ("INSIDE", "OUTSIDE"):
    layer.set_shape_style(0, line_align=way)
    fill, _ = layer.shape_placed(0)
    far = [p for p in fill[0][0] if p[0] > 1.1]
    assert far and all(on_circle(p, 1e-3) for p in far), (way, "the fill stops short of the edge", far[:4])
layer.set_shape_style(1, has_outline=True)
layer.set_shape_style(0, line_align="MIDDLE")

# --- Saved and opened again ----------------------------------------------------------------------------------------
folder = tempfile.mkdtemp()
path = os.path.join(folder, "sub_lines.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}
layer = L.active
assert layer.shape_style(1)["use_parent_line"] is False, "saved"
assert layer.shape_style(1)["line"] == RED
assert len(layer.evaluated_line_runs(1)["runs"]) == 1

# --- A reference changes a sub shape's line of its own ---------------------------------------------------------------
ops.mesh.select_none()
assert ops.layer.make_reference() == {'FINISHED'}
ref = L.active
assert ref.evaluated_line_runs(1)["runs"][0]["line"] == RED, "a reference follows its original"
ref.set_shape_style(1, line=(0.0, 1.0, 0.0, 1.0))
assert ref.evaluated_line_runs(1)["runs"][0]["line"] == (0.0, 1.0, 0.0, 1.0)
assert layer.evaluated_line_runs(1)["runs"][0]["line"] == RED, "the original keeps its own"
looks = ref.reference_overrides()["looks"]
assert any("line" in v for v in looks.values()), looks
L.active = layer

# --- Apply: baked in, the edges take the parent's line, and it says so -------------------------------------------
before = wm.banner_report()[0]
assert ops.mesh.shape_apply(shape=str(layer.shape_ids[1])) == {'FINISHED'}
report = wm.banner_report()
assert report[0] != before and report[1] == "WARNING" and "parent's line" in report[3], report
assert layer.shape_count == 1 or layer.shape_style(0)["parent"] == -1
root = layer.evaluated_line_runs(0)
assert len(root["runs"]) == 1 and root["runs"][0]["closed"] and root["runs"][0]["line"] == (0.0, 0.0, 0.0, 1.0), root
# Applying one that used its parent's line says nothing of lines.
layer = scene()
before = wm.banner_report()
assert ops.mesh.shape_apply(shape=str(layer.shape_ids[1])) == {'FINISHED'}
assert "line" not in wm.banner_report()[3] or wm.banner_report()[0] == before[0], wm.banner_report()

# --- Bent by an Envelope, a line is drawn by its edges: those too end flat where the other line goes on ----------------
layer = scene()
layer.set_shape_style(0, line_width=0.2)
layer.set_shape_style(1, use_parent_line=False, line_width=0.02)
ops.mesh.select_none()
assert ops.layer.new() == {'FINISHED'}
cage = L.active
cage.name = "Cage"
cage.add_curve([(-0.5, -0.5), (2.0, -0.5), (2.0, 1.5), (-0.5, 1.5)], closed=True, fill=False)
cage.visible = False
L.active = layer
assert ops.object.modifier_add(type="CAGE_DEFORM") == {'FINISHED'}
layer.modifier_set(0, layer="Cage", shape=cage.shapes[0][0], cage_method="ENVELOPE")
oanim.data.document.frame_current = 10
cage.set_point(2, (2.0, 1.502))
rings = layer.evaluated_line_edges(0)
assert rings, "the line is drawn by its edges"
# The circle crosses the square's right side at y 0.103 and 0.897.
past = [p for ring in rings for p in ring if p[0] > 0.8 and 0.12 < p[1] < 0.88]
assert not past, ("a round end sticks out past where the lines meet", past[:4])
assert all(any(math.dist(p, (x, y)) < 0.01 for ring in rings for p in ring) for x in (0.9, 1.1) for y in (0.103, 0.897)), \
    "as wide as the line at its ends"
oanim.data.document.frame_current = 0

# --- Drawn: the wide line's end is flat where the sub shape's begins, no round end over the fill there (in a window) ----
W, H, ZOOM = 480, 270, 200.0


def drawn_at(x, y, **how):
    pixels, _ = _oanim.render_kept(W, H, ZOOM, 0.7, 0.5, fresh=True, touch=True, **how)
    column, row = round(W / 2 + (x - 0.7) * ZOOM), round(H / 2 - (y - 0.5) * ZOOM)
    at = (row * W + column) * 4
    return tuple(pixels[at:at + 3])


layer = scene()
layer.set_shape_style(0, line_width=0.2, line=(0.0, 0.0, 0.0, 1.0), fill=(0.0, 1.0, 0.0, 1.0))
layer.set_shape_style(1, use_parent_line=False, line_width=0.02, line=RED)
if _oanim.render_kept(W, H, ZOOM, 0.7, 0.5) is not None:
    for how in ({}, {"solid": True}, {"final": True}):
        for up in (0.103, 0.897):
            inwards = 1 if up < 0.5 else -1
            assert max(drawn_at(0.95, up - 0.03 * inwards, **how)) < 30, ("the wide line up to its end", up, how)
            past = drawn_at(0.95, up + 0.05 * inwards, **how)
            assert past[1] > 200 and past[0] < 60, ("a round end sticks out past where the lines meet", up, how, past)

    # --- That line is drawn as any other but for its flat ends: see-through it covers each place once, at its corners too,
    # an Inside one stays in its shape, and one narrowed to nothing is gone
    def on_white(**how):
        """Each pixel's red and green, on white."""
        pixels, _ = _oanim.render_kept(W, H, ZOOM, 0.7, 0.5, fresh=True, touch=True, **how)
        return [(r + 255 - a, g + 255 - a) for r, g, a in zip(pixels[0::4], pixels[1::4], pixels[3::4])]

    GREEN = (0.0, 1.0, 0.0, 1.0)
    for how in ({}, {"solid": True}, {"final": True}):
        layer = scene()
        layer.set_shape_style(0, line_width=0.2, line=(0.0, 0.0, 0.0, 0.5), fill=GREEN)
        layer.set_shape_style(1, use_parent_line=False, line_width=0.02, line=GREEN, fill=GREEN)
        green = [g for _, g in on_white(**how)]
        twice = sum(g < 115 for g in green)
        assert min(green) < 140 and twice == 0, ("a see-through line laid twice", how, twice, min(green))

        layer = scene()
        layer.set_shape_style(0, line_width=0.25, line=(0.0, 0.0, 0.0, 1.0), fill=GREEN, line_align="INSIDE")
        layer.set_shape_style(1, use_parent_line=False, line_width=0.02, line=GREEN, fill=GREEN)
        pixels, left, top = on_white(**how), round(W / 2 - 0.7 * ZOOM), round(H / 2 - 0.5 * ZOOM)
        out = sum(max(pixels[r * W + c]) < 160 for r in range(H) for c in range(W) if c < left - 3 or r < top - 3)
        assert out == 0, ("an Inside line out of its shape", how, out)

        layer = scene()
        layer.set_shape_style(0, line_width=0.1, line=(0.0, 0.0, 0.0, 1.0), fill=GREEN)
        layer.set_shape_style(1, use_parent_line=False, line_width=0.02, line=GREEN, fill=GREEN)
        ops.mesh.select_none()
        layer.select_points([0, 1])
        assert ops.mesh.points_mean_set(what="WIDTH", value="0") == {'FINISHED'}
        pixels, bottom = on_white(**how), round(H / 2 + 0.5 * ZOOM)
        darkest = min(pixels[r * W + left + 100][1] for r in range(bottom - 3, bottom + 4))
        assert darkest > 200, ("a line narrowed to nothing drawn as a hair", how, darkest)

    # --- A small Smoothing turns the sub shape's wide line into the parent's side just before its end: its end is cut
    # there, not a strip off the line before it, and one that folds back into it stays in one piece
    for how in ({}, {"solid": True}, {"final": True}):
        for smoothing in (0.01, 0.05):
            ops.wm.read_homefile(confirmed="1")
            layer = L.active
            assert layer.add_primitive("BOX", [(0.0, -0.1), (1.4, 0.3)], fill=True)
            assert layer.add_primitive("BOX", [(0.45, 0.0), (0.95, 0.9)], fill=True)
            ids = layer.shape_ids
            low, tall = sorted(ids, key=lambda i: max(p[1] for p in layer.shape_outline(ids.index(i))[0]))
            ops.mesh.select_all()
            assert ops.mesh.peak() == {'FINISHED'}
            ops.mesh.select_none()
            assert ops.mesh.shape_parent_set(shape=str(tall), parent=str(low)) == {'FINISHED'}
            assert ops.mesh.shape_smoothing_set(shape=str(tall), value=str(smoothing)) == {'FINISHED'}
            ids = layer.shape_ids
            layer.set_shape_style(ids.index(low), line_width=0.02, line=(0.0, 0.0, 0.0, 1.0), fill=GREEN)
            layer.set_shape_style(ids.index(tall), use_parent_line=False, line_width=0.2, line=RED)
            side = [drawn_at(0.45 - 0.08, 0.36 + 0.02 * i, **how) for i in range(24)]
            assert min(p[0] for p in side) > 200, ("a strip off the line's side", smoothing, how, [p[0] for p in side])

            ops.wm.read_homefile(confirmed="1")
            layer = L.active
            assert layer.add_primitive("CIRCLE", [(0.5, 0.0), (0.9, 0.4)], fill=True)
            circle = layer.shape_ids[0]
            ops.mesh.select_none()
            layer.add_curve([(0.19, 0.477), (0.64, 0.491), (1.09, 0.477), (0.64, 0.387)], closed=True, fill=True)
            bar = next(i for i in layer.shape_ids if i != circle)
            ops.mesh.select_none()
            layer.select_points(range(4, 8))
            assert ops.mesh.peak() == {'FINISHED'}
            ops.mesh.select_none()
            assert ops.mesh.shape_parent_set(shape=str(circle), parent=str(bar)) == {'FINISHED'}
            assert ops.mesh.shape_smoothing_set(shape=str(circle), value=str(smoothing)) == {'FINISHED'}
            ids = layer.shape_ids
            layer.set_shape_style(ids.index(bar), has_outline=False, fill=GREEN)
            layer.set_shape_style(ids.index(circle), use_parent_line=False, line_width=0.1, line=RED)
            around = [math.radians(120 + 2 * i) for i in range(148)]
            gone = sum(drawn_at(0.7 + 0.2 * math.cos(a), 0.2 + 0.2 * math.sin(a), **how)[0] < 200 for a in around)
            assert gone == 0, ("a line that folds back into its parent's torn", smoothing, how, gone)

os.remove(path)
os.rmdir(folder)
# --- A shape's line placed Outside or Inside keeps its width to where a sub shape's own line goes on round a small
#     Smoothing: that rounding isn't in its way (it left a notch of page beside the sub shape's line) ----------------------
def widths_at_join(align, width, own, smoothing, op, circle):
    """The placed line's share of its width just before the join (right-hand side, along the box's top)."""
    assert oanim.ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    layer = oanim.data.layers.active
    layer.add_primitive("BOX", [(-0.8, -0.6), (0.8, 0.4)], fill=True)
    base = layer.shape_ids[0]
    oanim.ops.mesh.select_all()
    oanim.ops.mesh.peak()
    oanim.ops.mesh.select_none()
    layer.add_primitive("CIRCLE", circle, fill=True)
    sub = next(i for i in layer.shape_ids if i != base)
    assert oanim.ops.mesh.shape_parent_set(shape=sub, parent=base) == {"FINISHED"}
    oanim.ops.mesh.shape_op_set(shape=sub, op=op)
    assert oanim.ops.mesh.shape_smoothing_set(shape=sub, value=smoothing) == {"FINISHED"}
    at = lambda i: list(layer.shape_ids).index(i)
    layer.set_shape_style(at(base), has_outline=True, line_width=width, line_align=align)
    layer.set_shape_style(at(sub), has_outline=True, line_width=own, use_parent_line=False)
    runs, _ = layer.shape_placed(at(base), steps=16)
    side = 1.0 if align == "OUTSIDE" else -1.0
    # Along the top's straight stretch, the line's middle is as far from it as half its width there.
    end = circle[1][0] + smoothing + 0.02
    near = [side * (y - 0.4) / (width / 2) for points, _, _ in runs for x, y in points if end < x < end + 0.05]
    assert near, runs
    return min(near)


for width, own, smoothing in ((0.12, 0.012, 0.04), (0.12, 0.012, 0.05), (0.2, 0.03, 0.08)):
    share = widths_at_join("OUTSIDE", width, own, smoothing, "UNION", [(-0.4, 0.1), (0.4, 0.75)])
    assert share > 0.97, ("the line narrows beside the rounding", width, own, smoothing, share)
# Far wider than the rounding, the line narrows as before: its whole width would come out past the other side.
share = widths_at_join("INSIDE", 0.2, 0.16, 0.04, "SUBTRACT", [(-0.35, 0.1), (0.35, 0.75)])
assert share < 0.9, ("the line comes out past the corner", share)
share = widths_at_join("OUTSIDE", 0.12, 0.16, 0.02, "UNION", [(-0.4, 0.1), (0.4, 0.75)])
assert share < 0.65, ("the line is wider beside the rounding than it fits", share)

print("sub shape lines OK")
