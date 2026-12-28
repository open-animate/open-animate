"""The shape tree: a closed shape put under another (mesh.shape_parent_set) is its sub shape, its Operation (Union,
Subtract, Intersect, Exclude) acting on it, its Smoothing (keyable) rounding where their outlines cross. The result
keeps the drawing's curves: the parent's points it still runs through, with their handles; new places only where the
outlines cross. Sub shapes draw nothing of their own; an eye closed stops a shape drawing (and a sub shape acting).

Run with:  OpenAnimate --background --python tests/test_shape_tree.py
"""

import json
import math
import os
import tempfile
import zipfile

import oanim

ops, L = oanim.ops, oanim.data.layers


def scene():
    """A filled square (shape 0, curve 0) and over its right edge a filled circle round (1.05, 0.5), radius 0.4
    (shape 1, curve 1)."""
    ops.wm.read_homefile(confirmed="1")
    layer = L.active
    assert layer.add_primitive("BOX", [(0.0, 0.0), (1.0, 1.0)], fill=True)
    assert layer.add_primitive("CIRCLE", [(0.65, 0.1), (1.45, 0.9)], fill=True)
    assert layer.shape_count == 2, layer.shape_count
    # The Shape tool's new shape went in at the bottom: the square back to the bottom, as drawn first.
    if layer.shape_runs(0)[0][0][0] != 0:
        circle_id = layer.shape_ids[0]
        ops.mesh.shape_parent_set(shape=str(circle_id), parent=str(layer.shape_ids[1]))
        ops.mesh.shape_parent_set(shape=str(circle_id))
    assert layer.shape_runs(0)[0][0][0] == 0 and layer.shape_runs(1)[0][0][0] == 1, layer.shape_runs(0)
    # An undo step of their own (a script's edits join the next operator's).
    ops.mesh.select_none()
    return layer


def ids(layer):
    return layer.shape_ids


def under(layer, child, parent):
    return ops.mesh.shape_parent_set(shape=str(ids(layer)[child]), parent=str(ids(layer)[parent]))


def fills(layer, shape, point):
    return layer.evaluated_shape(shape, point)["contains"]


def close(a, b, eps=1e-4):
    return all(abs(x - y) < eps for x, y in zip(a, b))


def on_curve(layer, curve):
    return next(i for i in range(layer.shape_count) if layer.shape_runs(i)[0][0][0] == curve)


def names(layer):
    """Each shape (bottom first) by the curve it is on: a, b, c, d for curves 0 to 3."""
    return ["abcd"[layer.shape_runs(i)[0][0][0]] for i in range(layer.shape_count)]


def point_at(layer, pos, eps=1e-3):
    found = [i for i, p in enumerate(layer.points) if close(p[:2], pos, eps)]
    return found[0] if found else -1


def picked_points(layer):
    return sorted(i for i, p in enumerate(layer.points) if p[2])


# --- Putting a shape under another: Union until changed ------------------------------------------------------------
layer = scene()
square, circle = ids(layer)
assert under(layer, 1, 0) == {'FINISHED'}
style = layer.shape_style(1)
assert style["parent"] == 0 and style["op"] == "UNION", style
assert fills(layer, 0, (1.3, 0.5)), "the circle's part outside the square is the square's now"
assert fills(layer, 0, (0.3, 0.5))
assert layer.evaluated_shape(1)["merged"], "the sub shape draws nothing of its own"
# Undone, the circle is a shape of its own again, the square only itself.
ops.ed.undo()
assert layer.shape_style(1)["parent"] == -1
assert not fills(layer, 0, (1.3, 0.5))

# --- The result keeps the drawing's curves -------------------------------------------------------------------------
layer = scene()
under(layer, 1, 0)
tree = layer.shape_tree(0)
assert not tree["empty"] and len(tree["loops"]) == 1, tree
nodes = tree["loops"][0]["nodes"]
kept = sorted(n["point"] for n in nodes if n["shape"] == 0 and n["point"] >= 0)
assert kept == [0, 1, 2, 3], ("the square's four corners stay, as the same points", kept, nodes)
crossings = [n["pos"] for n in nodes if n["point"] < 0]
assert len(crossings) == 2, ("new places only where the outlines cross", crossings)
# The circle meets x = 1 at y = 0.5 -+ 0.3969 (a four point circle is round to a few ten thousandths).
assert any(close(c, (1.0, 0.1031), 1e-3) for c in crossings) and any(close(c, (1.0, 0.8969), 1e-3) for c in crossings), crossings
# The circle's point on its far side, with the handles it has.
far = [n for n in nodes if n["shape"] == 1 and n["point"] >= 0 and close(n["pos"], (1.45, 0.5), 1e-3)]
assert len(far) == 1, nodes
# Its handles as drawn (the circle is curve 1, its points in order).
circle_points = layer.curve_points(1)
drawn = layer.curve_handles(1)[circle_points.index(far[0]["point"])]
assert close((far[0]["pos"][0] + far[0]["out"][0], far[0]["pos"][1] + far[0]["out"][1]), drawn[2]), (far[0], drawn)

# --- Each operation ---------------------------------------------------------------------------------------------------
for op, inside, middle, outside in (("UNION", True, True, True), ("SUBTRACT", True, False, False),
                                    ("INTERSECT", False, True, False), ("EXCLUDE", True, False, True)):
    layer = scene()
    under(layer, 1, 0)
    if op != "UNION":
        assert ops.mesh.shape_op_set(shape=str(ids(layer)[1]), op=op) == {'FINISHED'}
    assert layer.shape_style(1)["op"] == op
    got = (fills(layer, 0, (0.3, 0.5)), fills(layer, 0, (0.9, 0.5)), fills(layer, 0, (1.3, 0.5)))
    assert got == (inside, middle, outside), (op, got)
# The same operation again changes nothing.
assert ops.mesh.shape_op_set(shape=str(ids(layer)[1]), op="EXCLUDE") == {'CANCELLED'}
assert ops.mesh.shape_op_set(shape=str(ids(layer)[1]), op="SIDEWAYS") == {'CANCELLED'}

# --- Subtract cuts a hole through the middle: the result has two loops ---------------------------------------------
layer = scene()
assert layer.add_primitive("CIRCLE", [(0.4, 0.4), (0.6, 0.6)], fill=True)
ops.mesh.shape_parent_set(shape=str(ids(layer)[on_curve(layer, 2)]), parent=str(ids(layer)[on_curve(layer, 0)]))
ops.mesh.shape_op_set(shape=str(ids(layer)[on_curve(layer, 2)]), op="SUBTRACT")
square = on_curve(layer, 0)
tree = layer.shape_tree(square)
assert sorted(l["hole"] for l in tree["loops"]) == [False, True], tree["loops"]
assert not fills(layer, square, (0.5, 0.5)) and fills(layer, square, (0.2, 0.5))

# --- Smoothing rounds where the outlines cross, growing in from nothing ----------------------------------------------
layer = scene()
under(layer, 1, 0)
notch = (1.006, 0.905)
assert not fills(layer, 0, notch)
assert ops.mesh.shape_smoothing_set(shape=str(ids(layer)[1]), value="0.05") == {'FINISHED'}
assert abs(layer.shape_style(1)["smoothing"] - 0.05) < 1e-6
assert fills(layer, 0, notch), "the corner where they cross is filled in, rounded"
assert not fills(layer, 0, (1.2, 0.98)), "only near the crossing"
# A rounding is a few cubics, not a polyline.
nodes = layer.shape_tree(0)["loops"][0]["nodes"]
assert len(nodes) < 20, len(nodes)
# Keyed: on frame 0 none, on frame 10 some; between, part way.
layer = scene()
under(layer, 1, 0)
doc = oanim.data.document
doc.auto_key = True
doc.frame_current = 10
ops.mesh.shape_smoothing_set(shape=str(ids(layer)[1]), value="0.05")
doc.frame_current = 0
assert layer.shape_style(1)["smoothing"] == 0.0, layer.shape_style(1)
assert not fills(layer, 0, notch)
doc.frame_current = 10
assert fills(layer, 0, notch)

# --- An eye closed: not drawn, and a sub shape stops acting ----------------------------------------------------------
layer = scene()
under(layer, 1, 0)
assert ops.mesh.shape_show_set(shape=str(ids(layer)[1]), show="FALSE") == {'FINISHED'}
assert not fills(layer, 0, (1.3, 0.5)), "the circle no longer adds"
assert ops.mesh.shape_show_set(shape=str(ids(layer)[1]), show="FALSE") == {'CANCELLED'}
assert ops.mesh.shape_show_set(shape=str(ids(layer)[0]), show="TOGGLE") == {'FINISHED'}
assert layer.evaluated_shape(0)["hidden"]

# --- Take Out of Parent: back in the list with its own look, in front of the tree it was in -------------------------
layer = scene()
layer.set_shape_style(1, fill=(0.1, 0.2, 0.9, 1.0))
under(layer, 1, 0)
assert ops.mesh.shape_parent_set(shape=str(ids(layer)[1])) == {'FINISHED'}
style = layer.shape_style(1)
assert style["parent"] == -1 and close(style["fill"], (0.1, 0.2, 0.9, 1.0)), style
assert not fills(layer, 0, (1.3, 0.5)) and fills(layer, 1, (1.3, 0.5))
assert ops.mesh.shape_parent_set(shape=str(ids(layer)[1])) == {'CANCELLED'}, "already out"

# --- What can't be a sub shape ----------------------------------------------------------------------------------------
layer = scene()
layer.add_curve([(2.0, 0.0), (3.0, 0.0), (3.0, 1.0)])
assert layer.shape_count == 3
assert ops.mesh.shape_parent_set(shape=str(ids(layer)[2]), parent=str(ids(layer)[0])) == {'CANCELLED'}, "an open line"
assert ops.mesh.shape_parent_set(shape=str(ids(layer)[0]), parent=str(ids(layer)[2])) == {'CANCELLED'}
assert under(layer, 0, 0) == {'CANCELLED'}, "itself"
under(layer, 1, 0)
assert under(layer, 0, 1) == {'CANCELLED'}, "under its own sub shape"

# --- Saved and opened ----------------------------------------------------------------------------------------------
layer = scene()
under(layer, 1, 0)
ops.mesh.shape_op_set(shape=str(ids(layer)[1]), op="INTERSECT")
ops.mesh.shape_smoothing_set(shape=str(ids(layer)[1]), value="0.03")
ops.mesh.shape_show_set(shape=str(ids(layer)[0]), show="FALSE")
path = os.path.join(tempfile.mkdtemp(), "tree.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
assert ops.wm.open_mainfile(filepath=path) == {'FINISHED'}
layer = L.active
child, parent = layer.shape_style(1), layer.shape_style(0)
assert child["parent"] == 0 and child["op"] == "INTERSECT" and abs(child["smoothing"] - 0.03) < 1e-6, child
assert not parent["shown"] and child["shown"], parent

# --- Its parent gone, a sub shape goes back into the list ----------------------------------------------------------
layer = scene()
under(layer, 1, 0)
assert ops.mesh.delete_shapes(shapes=str(ids(layer)[0])) == {'FINISHED'}
assert layer.shape_count == 1 and layer.shape_style(0)["parent"] == -1
shown = layer.evaluated_shape(0, (1.3, 0.5))
assert shown["contains"] and not shown["merged"], ("the circle draws as itself again", shown)
# Saved, it is under nothing.
path = os.path.join(tempfile.mkdtemp(), "orphan.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
with zipfile.ZipFile(path) as z:
    assert '"parent"' not in z.read("document.json").decode(), "no parent saved for it"


# --- The list's drops: above, below and into a row, each tree moving whole ------------------------------------------
layer = scene()
assert layer.add_primitive("BOX", [(3.0, 0.0), (4.0, 1.0)], fill=True)
assert layer.add_primitive("BOX", [(3.5, 0.5), (4.5, 1.5)], fill=True)
idx = lambda n: names(layer).index(n)
sid = lambda n: str(ids(layer)[idx(n)])
# Into: d goes under b, its tree just above b.
if names(layer) != ["a", "b", "c", "d"]:
    for n in "abcd":
        ops.mesh.shape_move(shape=sid(n), target=sid(names(layer)[-1]), place="ABOVE")
assert names(layer) == ["a", "b", "c", "d"], names(layer)
assert ops.mesh.shape_move(shape=sid("d"), target=sid("b"), place="INTO") == {'FINISHED'}
assert names(layer) == ["a", "b", "d", "c"] and layer.shape_style(idx("d"))["parent"] == idx("b"), names(layer)
# b (with d under it) above c: the two together, d still on b.
assert ops.mesh.shape_move(shape=sid("b"), target=sid("c"), place="ABOVE") == {'FINISHED'}
assert names(layer) == ["a", "c", "b", "d"], names(layer)
assert layer.shape_style(idx("d"))["parent"] == idx("b")
# Below a: the whole tree to the bottom.
assert ops.mesh.shape_move(shape=sid("b"), target=sid("a"), place="BELOW") == {'FINISHED'}
assert names(layer) == ["b", "d", "a", "c"], names(layer)
# Beside a sub shape: c below d joins b's tree, under d (acting first), as a Union.
assert ops.mesh.shape_move(shape=sid("c"), target=sid("d"), place="BELOW") == {'FINISHED'}
assert names(layer) == ["b", "c", "d", "a"], names(layer)
assert layer.shape_style(idx("c"))["parent"] == idx("b") and layer.shape_style(idx("c"))["op"] == "UNION"
# Out again: above b at the top level.
assert ops.mesh.shape_move(shape=sid("c"), target=sid("b"), place="ABOVE") == {'FINISHED'}
assert layer.shape_style(idx("c"))["parent"] == -1 and names(layer) == ["b", "d", "c", "a"], names(layer)
# Nowhere new: cancelled. Under its own sub shape: refused.
assert ops.mesh.shape_move(shape=sid("c"), target=sid("b"), place="ABOVE") == {'CANCELLED'}
assert ops.mesh.shape_move(shape=sid("b"), target=sid("d"), place="BELOW") == {'CANCELLED'}
assert ops.mesh.shape_move(shape=sid("b"), target=sid("d"), place="INTO") == {'CANCELLED'}
assert ops.mesh.shape_move(shape=sid("b"), target=sid("a"), place="SIDEWAYS") == {'CANCELLED'}
# Undone, back as it was.
ops.ed.undo()
assert names(layer) == ["b", "c", "d", "a"], names(layer)

# --- Several shapes moved at once (dragged in the Shapes list) -------------------------------------------------------
def order(want):
    """The four shapes loose, in this order."""
    for n in "abcd":
        ops.mesh.shape_parent_set(shape=sid(n))
    for n in want:
        ops.mesh.shape_move(shape=sid(n), target=sid(names(layer)[-1]), place="ABOVE")
    assert names(layer) == list(want), names(layer)
    assert all(layer.shape_style(idx(n))["parent"] == -1 for n in want)


def many(*which):
    return ",".join(sid(n) for n in which)


# Apart in the list, they land together, in the order they were in whatever order they are named, as one undo step.
order("abcd")
assert ops.mesh.shape_move(shapes=many("c", "a"), target=sid("d"), place="ABOVE") == {'FINISHED'}
assert names(layer) == ["b", "d", "a", "c"], names(layer)
ops.ed.undo()
assert names(layer) == ["a", "b", "c", "d"], names(layer)
assert ops.mesh.shape_move(shapes=many("b", "d"), target=sid("a"), place="BELOW") == {'FINISHED'}
assert names(layer) == ["b", "d", "a", "c"], names(layer)
# Into: all of them under it, on top of what was there.
order("abcd")
ops.mesh.shape_parent_set(shape=sid("c"), parent=sid("b"))
ops.mesh.shape_op_set(shape=sid("c"), op="SUBTRACT")
assert names(layer) == ["a", "b", "c", "d"], names(layer)
assert ops.mesh.shape_move(shapes=many("a", "d"), target=sid("b"), place="INTO") == {'FINISHED'}
assert names(layer) == ["b", "c", "a", "d"], names(layer)
assert [layer.shape_style(idx(n))["parent"] for n in "cad"] == [idx("b")] * 3
# One already there keeps its Operation; all of them there already, nothing to do.
assert ops.mesh.shape_move(shapes=many("c", "a"), target=sid("b"), place="INTO") == {'CANCELLED'}
ops.mesh.shape_parent_set(shape=sid("d"))
assert ops.mesh.shape_move(shapes=many("c", "d"), target=sid("b"), place="INTO") == {'FINISHED'}
assert names(layer) == ["b", "a", "c", "d"], names(layer)
assert [layer.shape_style(idx(n))["op"] for n in "cd"] == ["SUBTRACT", "UNION"]
# A sub shape named with the one it is under stays under it.
order("abcd")
ops.mesh.shape_parent_set(shape=sid("b"), parent=sid("a"))
assert ops.mesh.shape_move(shapes=many("a", "b", "c"), target=sid("d"), place="ABOVE") == {'FINISHED'}
assert names(layer) == ["d", "a", "b", "c"], names(layer)
assert layer.shape_style(idx("b"))["parent"] == idx("a") and layer.shape_style(idx("c"))["parent"] == -1
# A tree whose inner shape stands between its outer ones keeps its order too.
order("abcd")
for child, parent in (("b", "a"), ("d", "a"), ("c", "b")):
    ops.mesh.shape_parent_set(shape=sid(child), parent=sid(parent))
assert names(layer) == ["a", "b", "c", "d"], names(layer)
a, *_ = known = list(ids(layer))
layer.add_primitive("BOX", [(3.0, 3.0), (4.0, 4.0)], fill=True)
ops.mesh.select_none()
e = next(i for i in ids(layer) if i not in known)
rest = [i for i in ids(layer) if i != e]
for place in ("BELOW", "ABOVE", "BELOW"):
    ops.mesh.shape_move(shape=str(a), target=str(e), place=place)
    assert [i for i in ids(layer) if i != e] == rest, (place, ids(layer))
    assert (ids(layer)[0] == e) == (place == "ABOVE"), (place, ids(layer))
assert ops.mesh.delete_shapes(shapes=str(e)) == {'FINISHED'}
order("abcd")
ops.mesh.shape_parent_set(shape=sid("b"), parent=sid("a"))
assert ops.mesh.shape_move(shapes=many("a", "b", "c"), target=sid("d"), place="ABOVE") == {'FINISHED'}
# Beside a sub shape, all of them join it.
assert ops.mesh.shape_move(shapes=many("d", "c"), target=sid("b"), place="BELOW") == {'FINISHED'}
assert names(layer) == ["a", "d", "c", "b"], names(layer)
assert [layer.shape_style(idx(n))["parent"] for n in "dcb"] == [idx("a")] * 3
# Onto one of themselves, or with one that isn't there: nothing moves.
order("abcd")
for bad in ({"shapes": many("a", "c"), "target": sid("c"), "place": "ABOVE"},
            {"shapes": many("a", "c"), "target": sid("c"), "place": "INTO"},
            {"shapes": sid("a") + ",999999", "target": sid("d"), "place": "ABOVE"},
            {"shapes": many("a", "b"), "target": "999999", "place": "ABOVE"},
            {"shapes": "", "target": sid("d"), "place": "ABOVE"}):
    assert ops.mesh.shape_move(**bad) == {'CANCELLED'}, bad
    assert names(layer) == ["a", "b", "c", "d"], names(layer)
# An open line among them can't go under a shape: none of them does.
layer.add_curve([(-0.5, -0.5), (-0.3, -0.2), (-0.2, -0.4)])
ops.mesh.select_none()
before = list(ids(layer))
line = str(max(before))
box = str(min(before))
other = str(sorted(before)[1])
assert ops.mesh.shape_move(shapes=box + "," + line, target=other, place="INTO") == {'CANCELLED'}
assert list(ids(layer)) == before and all(layer.shape_style(i)["parent"] == -1 for i in range(5))

# --- A file whose tree stands in two pieces opens with it whole ------------------------------------------------------
layer = scene()
under(layer, 1, 0)
assert layer.add_primitive("BOX", [(3.0, 0.0), (4.0, 1.0)], fill=True)
path = os.path.join(tempfile.mkdtemp(), "split.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
with zipfile.ZipFile(path) as z:
    entries = {n: z.read(n) for n in z.namelist()}
doc_json = json.loads(entries["document.json"])


def shape_lists(node):
    if isinstance(node, dict):
        if isinstance(node.get("shapes"), list) and node["shapes"] and isinstance(node["shapes"][0], dict):
            yield node["shapes"]
        for v in node.values():
            yield from shape_lists(v)
    elif isinstance(node, list):
        for v in node:
            yield from shape_lists(v)


shapes = next(l for l in shape_lists(doc_json) if len(l) == 3)
# The new box (on curve 2) put between the square and the circle under it.
box = next(x for x in shapes if not x.get("parent") and x is not shapes[0] and shapes.index(x) != 0
           and all(e[0] == 2 if isinstance(e, list) else True for e in x.get("edges", [])))
shapes.remove(box)
shapes.insert(1, box)
entries["document.json"] = json.dumps(doc_json).encode()
with zipfile.ZipFile(path, "w") as z:
    for n, data in entries.items():
        z.writestr(n, data)
assert ops.wm.open_mainfile(filepath=path) == {'FINISHED'}
layer = L.active
order = [(layer.shape_runs(i)[0][0][0], layer.shape_style(i)["parent"]) for i in range(layer.shape_count)]
assert order[0] == (0, -1) and order[1][1] == 0 and order[2][1] == -1, ("the circle back on top of its square", order)

# --- Copies: a duplicated tree is a tree of its own -----------------------------------------------------------------
layer = scene()
under(layer, 1, 0)
layer.select_points(list(range(layer.point_count)))
assert ops.mesh.duplicate_move() == {'FINISHED'}
tree = [(layer.shape_runs(i)[0][0][0], layer.shape_style(i)["parent"]) for i in range(layer.shape_count)]
assert tree == [(0, -1), (1, 0), (2, -1), (3, 2)], ("the copied circle under the copied square", tree)


# --- Apply: the sub shape baked into its parent, the points it still runs through kept ------------------------------
layer = scene()
under(layer, 1, 0)
corner_ids = [layer.point_ids[point_at(layer, c)] for c in ((0, 0), (1, 0), (1, 1), (0, 1))]
far_id = layer.point_ids[point_at(layer, (1.45, 0.5))]
near = point_at(layer, (0.65, 0.5))
assert near >= 0
assert ops.mesh.shape_apply(shape=str(ids(layer)[1])) == {'FINISHED'}
assert layer.shape_count == 1 and layer.shape_style(0)["parent"] == -1
assert layer.curve_count == 1, "the outline is one curve of the shape's own; the old curves went"
# The square's corners and the circle's far point are the same points; its point inside the square went; two new
# where they cross.
assert [layer.point_ids[point_at(layer, c)] for c in ((0, 0), (1, 0), (1, 1), (0, 1))] == corner_ids
assert layer.point_ids[point_at(layer, (1.45, 0.5))] == far_id
assert point_at(layer, (0.65, 0.5)) < 0 and layer.point_count == 9, layer.points
assert point_at(layer, (1.0, 0.1031)) >= 0 and point_at(layer, (1.0, 0.8969)) >= 0
assert fills(layer, 0, (0.3, 0.5)) and fills(layer, 0, (1.3, 0.5)) and not fills(layer, 0, (1.2, 0.98))
ops.ed.undo()
assert layer.shape_count == 2 and layer.shape_style(1)["parent"] == 0 and layer.point_count == 8

# A hole cut through the middle comes in as a loop of its own.
layer = scene()
assert layer.add_primitive("CIRCLE", [(0.4, 0.4), (0.6, 0.6)], fill=True)
ops.mesh.shape_parent_set(shape=str(ids(layer)[on_curve(layer, 2)]), parent=str(ids(layer)[on_curve(layer, 0)]))
ops.mesh.shape_op_set(shape=str(ids(layer)[on_curve(layer, 2)]), op="SUBTRACT")
assert ops.mesh.shape_apply(shape=str(ids(layer)[on_curve(layer, 2)])) == {'FINISHED'}
square = next(i for i in range(layer.shape_count) if fills(layer, i, (0.2, 0.5)))
assert len(layer.shape_runs(square)) == 2 and not fills(layer, square, (0.5, 0.5)), layer.shape_runs(square)

# Only the sub shapes up to the one applied: one above it stays a sub shape.
layer = scene()
assert layer.add_primitive("CIRCLE", [(0.4, 0.4), (0.6, 0.6)], fill=True)
ops.mesh.shape_parent_set(shape=str(ids(layer)[on_curve(layer, 1)]), parent=str(ids(layer)[on_curve(layer, 0)]))
ops.mesh.shape_parent_set(shape=str(ids(layer)[on_curve(layer, 2)]), parent=str(ids(layer)[on_curve(layer, 0)]))
ops.mesh.shape_op_set(shape=str(ids(layer)[on_curve(layer, 2)]), op="SUBTRACT")
assert ops.mesh.shape_apply(shape=str(ids(layer)[on_curve(layer, 1)])) == {'FINISHED'}
assert layer.shape_count == 2
hole = next(i for i in range(layer.shape_count) if layer.shape_style(i)["parent"] >= 0)
assert layer.shape_style(hole)["op"] == "SUBTRACT"
assert fills(layer, layer.shape_style(hole)["parent"], (1.3, 0.5)), "the circle is part of the square now"

# Refused: off Setup, a hidden sub shape, a shape under nothing.
layer = scene()
under(layer, 1, 0)
oanim.data.document.frame_current = 5
assert ops.mesh.shape_apply(shape=str(ids(layer)[1])) == {'CANCELLED'}
oanim.data.document.frame_current = 0
ops.mesh.shape_show_set(shape=str(ids(layer)[1]), show="FALSE")
assert ops.mesh.shape_apply(shape=str(ids(layer)[1])) == {'CANCELLED'}
assert ops.mesh.shape_apply(shape=str(ids(layer)[0])) == {'CANCELLED'}
assert layer.shape_count == 2

# --- Selection modes 3 and 4: whole shapes, and shapes with their sub shapes ------------------------------------------
layer = scene()
under(layer, 1, 0)
square_points = sorted(layer.curve_points(0))
circle_points = sorted(layer.curve_points(1))
assert oanim.wm.event_simulate("3", area="Viewport")
# Where both are, the top one (the circle, a sub shape, by its own outline); clicked again there, the square.
oanim.wm.select_click(0.9, 0.5, 1000.0)
assert picked_points(layer) == circle_points, picked_points(layer)
oanim.wm.select_click(0.9, 0.5, 1000.0)
assert picked_points(layer) == square_points, picked_points(layer)
# A press on the shape picked grabs it, though the circle is over it there.
grab = oanim.wm.select_press_grab(0.9, 0.5, 1000.0, False, False)
assert grab == [(layer.id, square_points)] or sorted(grab[0][1]) == square_points, grab
# Points picked otherwise grow to their whole shape.
ops.mesh.select_none()
layer.select_points([square_points[0]])
ops.mesh.select_mode_shape()
assert picked_points(layer) == square_points
# Shape Group: the tree whole, wherever it is clicked.
assert oanim.wm.event_simulate("4", area="Viewport")
oanim.wm.select_click(1.3, 0.5, 1000.0)
assert picked_points(layer) == sorted(square_points + circle_points), picked_points(layer)
oanim.wm.select_click(5.0, 5.0, 1000.0)
assert picked_points(layer) == [], "a click on nothing lets go"
ops.mesh.select_mode_point()

# --- A hair-thin sliver with a hole cut across it: the hole stays a hole ------------------------------------------------
# (Its two sides cross the hole's outline nearer to each other than samples tell apart; found exactly they changed places,
# and the outline ran the whole way round the hole, filling it.)
for x, y, r, gap, slope in ((0.27285874941370264, 0.13681211045621489, 0.1551765092770703, 8.648325266481564e-06, 0.7489824200616155),
                            (0.059346777758518265, -0.2181988054447321, 0.08548344605855013, 0.0016619940443059146, 1.0501563838529762),
                            (0.13356745790350105, -0.1304601327281132, 0.05416897636522448, 3.735205498287703e-05, -0.6462554143338833)):
    oanim.ops.layer.new()
    sliver = oanim.data.layers.active
    lo, hi = y + slope * (-1 - x), y + slope * (1 - x)
    sliver.add_curve([(-1, lo - 0.2), (-1.4, lo), (-1, lo + 0.2), (-1, lo), (1, hi), (1, hi - gap), (-1, lo - gap)],
                     closed=True, fill=True)
    sliver.add_curve([(x - r, y), (x, y - r), (x + r, y), (x, y + r)], closed=True, fill=True)
    body, hole = sliver.shape_ids
    assert oanim.ops.mesh.shape_parent_set(shape=str(hole), parent=str(body)) == {"FINISHED"}
    oanim.ops.mesh.shape_op_set(shape=str(hole), op="SUBTRACT")
    off = r * 0.5 / (1 + slope * slope) ** 0.5
    for side in (1, -1):
        assert not sliver.evaluated_shape(0, (x - side * slope * off, y + side * off))["contains"], (x, y, side)
    assert sliver.evaluated_shape(0, (-1.2, lo))["contains"]

# --- Outlines that touch, rounded: the joint between them stays where they are ------------------------------------------
# (Running almost the same way they gave it handles a thousand times its length: a spike out across the canvas.)
def ring(cx, r):
    return [(cx - r, 0), (cx, -r), (cx + r, 0), (cx, r)]


for r, op in ((0.12, "EXCLUDE"), (0.12, "SUBTRACT"), (0.36, "INTERSECT"), (0.32, "INTERSECT")):
    oanim.ops.layer.new()
    touch = oanim.data.layers.active
    touch.add_curve(ring(0.0, 0.4), closed=True, fill=True)
    touch.add_curve(ring(0.4 - r, r), closed=True, fill=True)
    outer, inner = touch.shape_ids
    assert oanim.ops.mesh.shape_parent_set(shape=str(inner), parent=str(outer)) == {"FINISHED"}
    oanim.ops.mesh.shape_op_set(shape=str(inner), op=op)
    assert oanim.ops.mesh.shape_smoothing_set(shape=str(inner), value="0.1") == {"FINISHED"}
    drawn = [q for run in touch.evaluated_line_runs(0)["runs"] for q in run["points"]]
    assert drawn and max(math.hypot(q[0], q[1]) for q in drawn) < 0.402, (r, op, max(math.hypot(*q[:2]) for q in drawn))

# --- Bent by a deform set to Envelope, which draws a line by its edges: round what the sub shapes leave, exactly as with
# them applied, not round the parent's own outline.
def bent(kind, op):
    layer = scene()
    layer.set_shape_style(0, has_outline=True, line_width=0.04)
    layer.set_shape_style(1, has_outline=True, line_width=0.04)
    assert ops.mesh.shape_parent_set(shape=str(ids(layer)[1]), parent=str(ids(layer)[0])) == {"FINISHED"}
    if op != "UNION":
        assert ops.mesh.shape_op_set(shape=str(ids(layer)[1]), op=op) == {"FINISHED"}
    ops.layer.new()
    by = L.active
    by.name = "By"
    if kind == "CURVE_DEFORM":
        by.add_curve([(-0.3, 0.5), (0.7, 0.5), (1.7, 0.5)], closed=False)
    else:
        by.add_curve([(-0.3, -0.3), (1.7, -0.3), (1.7, 1.3), (-0.3, 1.3)], closed=True, fill=False)
    L.active = layer
    assert ops.object.modifier_add(type=kind) == {"FINISHED"}
    layer.modifier_set(0, layer="By", shape=by.shapes[0][0],
                       **{"curve_method" if kind == "CURVE_DEFORM" else "cage_method": "ENVELOPE"})
    oanim.data.document.frame_current = 12
    by.set_point(1, (0.75, 0.8) if kind == "CURVE_DEFORM" else (1.6, -0.1))
    return layer


for kind in ("CURVE_DEFORM", "CAGE_DEFORM"):
    for op in ("UNION", "SUBTRACT"):
        layer = bent(kind, op)
        shown = layer.evaluated_line_edges(0)
        assert shown, (kind, op, "a plain line is drawn by its edges")
        oanim.data.document.frame_current = 0
        ops.mesh.select_all()
        assert ops.mesh.shape_apply(shape=str(ids(layer)[1])) == {"FINISHED"}
        oanim.data.document.frame_current = 12
        applied = [p for ring in layer.evaluated_line_edges(0) for p in ring]
        off = max(min(math.dist(p, q) for q in applied) for ring in shown for p in ring[::5])
        assert off < 0.01, (kind, op, "the line goes this far off the outline the sub shape leaves", off)

def area_left(layer):
    """The area of what the first shape and its sub shapes leave."""
    area = 0.0
    for loop in layer.shape_tree(0)["loops"]:
        nodes, points = loop["nodes"], []
        for a, b in zip(nodes, nodes[1:] + nodes[:1]):
            c = (a["pos"], [p + h for p, h in zip(a["pos"], a["out"])], [p + h for p, h in zip(b["pos"], b["in"])], b["pos"])
            points += [tuple((1 - t) ** 3 * c[0][k] + 3 * (1 - t) ** 2 * t * c[1][k] + 3 * (1 - t) * t * t * c[2][k] +
                             t ** 3 * c[3][k] for k in (0, 1)) for t in (i / 16 for i in range(16))]
        area += sum(a[0] * b[1] - a[1] * b[0] for a, b in zip(points, points[1:] + points[:1])) / 2
    return abs(area)


# --- A corner rounded by Smoothing as the sub shape goes past, a little each frame: the area changes evenly, with no corner cut
# another way on a frame and back on the next
BIG = [(.091, -.415), (.492, -.103), (.319, .291), (-.188, .358), (-.33, -.13)]
SMALL = [(-.021, .485), (-.284, .349), (-.299, .053), (-.049, -.108), (.215, .028), (.229, .324)]
for op in ("SUBTRACT", "EXCLUDE"):
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.auto_key = True
    layer = L.active
    layer.add_curve(BIG, closed=True, fill=True)
    ops.mesh.select_none()
    layer.add_curve(SMALL, closed=True, fill=True)
    ops.mesh.select_none()
    assert under(layer, 1, 0) == {"FINISHED"}
    assert ops.mesh.shape_op_set(shape=str(ids(layer)[1]), op=op) == {"FINISHED"}
    assert ops.mesh.shape_smoothing_set(shape=str(ids(layer)[1]), value="0.05") == {"FINISHED"}
    doc.frame_current = 121
    layer.select_points(layer.curve_points(1))
    ops.mesh.translate(move_x=".05", move_y=".033")
    areas = []
    for f in range(8, 44):
        doc.frame_current = f
        areas.append(area_left(layer))
    # How far each frame's area is off the middle of its neighbours'.
    jumps = [abs(b - (a + c) / 2) for a, b, c in zip(areas, areas[1:], areas[2:])]
    assert min(areas) > .05 and max(jumps) < 3e-5, (op, max(jumps), [round(a, 6) for a in areas])

# --- A box going past another's edges without changing how they cross: Smoothing rounds the same on every frame, whether a crossing is
# on one of the outline's samples, or the overlap so narrow that none falls in it
def slid(parent, child, by, op):
    out = []
    for smoothing in ("0", "0.05"):
        ops.wm.read_homefile(confirmed="1")
        doc = oanim.data.document
        doc.auto_key = True
        layer = L.active
        for x0, y0, x1, y1 in (parent, child):
            layer.add_curve([(x0, y0), (x1, y0), (x1, y1), (x0, y1)], closed=True, fill=True)
            layer.select_points(layer.curve_points(layer.curve_count - 1))
            assert ops.mesh.peak() == {"FINISHED"}
            ops.mesh.select_none()
        assert under(layer, 1, 0) == {"FINISHED"}
        if op != "UNION":
            assert ops.mesh.shape_op_set(shape=str(ids(layer)[1]), op=op) == {"FINISHED"}
        assert ops.mesh.shape_smoothing_set(shape=str(ids(layer)[1]), value=smoothing) in ({"FINISHED"}, {"CANCELLED"})
        doc.frame_current = 121
        layer.select_points(layer.curve_points(1))
        ops.mesh.translate(move_x=str(by))
        out.append([])
        for f in range(1, 61):
            doc.frame_current = f
            out[-1].append(area_left(layer))
    return [abs(a - b) for a, b in zip(*out)]


for parent, child, by, op in (((-.9, -.5, .9, .5), (-.4, -.1, .0, .7), .3, "UNION"), ((-.9, -.5, .9, .5), (-.4, -.1, .0, .7), .3, "SUBTRACT"),
                              ((-.9, -.5, .9, .5), (-.34, -.785, -.26, .785), .3, "INTERSECT"),
                              ((-.9, -.5, .9, .5), (-.4, -.785, -.2, .785), .3, "INTERSECT"),
                              ((-.9, -.5, .9, .5), (-.4, -.785, -.2, .785), .3, "EXCLUDE")):
    rounded = slid(parent, child, by, op)
    assert min(rounded) > 5e-4 and max(rounded) - min(rounded) < .1 * min(rounded), (child, op, min(rounded), max(rounded))

# --- A circle cut out of a box, or kept, going past the box's corner: the rounding stops at that corner, which stays, and nothing
# leaves the box
def outline(layer):
    out = []
    for loop in layer.shape_tree(0)["loops"]:
        nodes = loop["nodes"]
        for a, b in zip(nodes, nodes[1:] + nodes[:1]):
            c = (a["pos"], [p + h for p, h in zip(a["pos"], a["out"])], [p + h for p, h in zip(b["pos"], b["in"])], b["pos"])
            for t in (i / 16 for i in range(16)):
                w = ((1 - t) ** 3, 3 * (1 - t) ** 2 * t, 3 * (1 - t) * t * t, t ** 3)
                out.append(tuple(sum(k * p[i] for k, p in zip(w, c)) for i in (0, 1)))
    return out


for op in ("SUBTRACT", "INTERSECT"):
    for smoothing in (.05, .1, .3):
        ops.wm.read_homefile(confirmed="1")
        doc = oanim.data.document
        doc.auto_key = True
        layer = L.active
        assert layer.add_primitive("BOX", [(-.5, -.5), (.5, .5)], fill=True)
        assert layer.add_primitive("CIRCLE", [(-.4, .2), (.1, .7)], fill=True)
        ops.mesh.select_none()
        assert under(layer, 1, 0) == {"FINISHED"}
        assert ops.mesh.shape_op_set(shape=str(ids(layer)[1]), op=op) == {"FINISHED"}
        assert ops.mesh.shape_smoothing_set(shape=str(ids(layer)[1]), value=str(smoothing)) == {"FINISHED"}
        doc.frame_current = 61
        layer.select_points(layer.curve_points(1))
        ops.mesh.translate(move_x=".4", move_y="0")
        areas = []
        for f in range(1, 62):
            doc.frame_current = f
            edge = outline(layer)
            out = max(max(abs(x), abs(y)) for x, y in edge) - .5
            assert out < .001, (op, smoothing, f, out)
            if op == "SUBTRACT" and f < 40:
                assert min(math.dist(p, (.5, .5)) for p in edge) < 1e-3, (op, smoothing, f, "the corner is there")
            areas.append(area_left(layer))
        jumps = [abs(b - (a + c) / 2) for a, b, c in zip(areas, areas[1:], areas[2:])]
        assert max(jumps) < 2e-3, (op, smoothing, max(jumps))

# --- Moved or pasted into a layer of another size, a rounding is as big as it was, on its keyed frames too
for how in ("move", "paste"):
    for size in (.5, 2.0):
        ops.wm.read_homefile(confirmed="1")
        doc = oanim.data.document
        doc.auto_key = True
        layer = L.active
        layer.name = "from"
        layer.scale_x = layer.scale_y = size
        assert layer.add_primitive("BOX", [(-.5 / size, -.3 / size), (.5 / size, .3 / size)], fill=True)
        assert layer.add_primitive("BOX", [(-.2 / size, -.05 / size), (.23 / size, .5 / size)], fill=True)
        assert under(layer, 1, 0) == {"FINISHED"}
        assert ops.mesh.shape_op_set(shape=str(ids(layer)[1]), op="SUBTRACT") == {"FINISHED"}
        for frame, value in ((0, .05), (10, .1)):
            doc.frame_current = frame
            assert ops.mesh.shape_smoothing_set(shape=str(ids(layer)[1]), value=str(value / size)) == {"FINISHED"}
        was = []
        for frame in (0, 10):
            doc.frame_current = frame
            was.append(area_left(layer) * size * size)
        doc.frame_current = 0
        ops.layer.select_none()
        assert ops.layer.new() == {"FINISHED"}
        L.active.name = "to"
        ops.layer.select_none()
        L.active = L["from"]
        ops.mesh.select_all()
        if how == "move":
            assert ops.mesh.move_to_layer(target=str(L["to"].id)) == {"FINISHED"}
        else:
            assert ops.mesh.copy() == {"FINISHED"}
            ops.layer.select_none()
            L.active = L["to"]
            assert ops.mesh.paste(keyframes="1") == {"FINISHED"}
        now = []
        for frame in (0, 10):
            doc.frame_current = frame
            now.append(area_left(L["to"]))
        assert was[0] - was[1] > 1e-4 or was[1] - was[0] > 1e-4, (how, size, was)
        assert all(abs(a - b) < 2e-5 for a, b in zip(was, now)), (how, size, was, now)

print("test_shape_tree: OK")
