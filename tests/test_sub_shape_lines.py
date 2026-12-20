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

os.remove(path)
os.rmdir(folder)
print("sub shape lines OK")
