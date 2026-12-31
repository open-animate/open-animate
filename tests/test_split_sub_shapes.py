"""A shape with sub shapes falls in two, a point its halves share deleted, its edges there, cut by an eraser or taken apart by
Separate Fills: it looks as it did. Each part has the sub shapes that act on it: a hole over one goes with it, one over both
(or an Intersect, which cuts away the rest) is in each, on points of its own, with its Operation, Smoothing and the keys of
that, eye and look, the shapes under it, and what drives it. Parts something added lies across (Union, Exclude) stay one
shape. So it is where a sub shape comes over a part only on another frame. Undo gives the one shape back.

Run with:  OpenAnimate --background --python tests/test_split_sub_shapes.py
"""

import math

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
DONE = {'FINISHED'}
GRID = [(-0.7 + 0.05 * i + 0.003, -0.3 + 0.05 * j + 0.004) for i in range(29) for j in range(13)]


def box(x0, x1, y=0.05):
    return [(x0, -y), (x1, -y), (x1, y), (x0, y)]


LEFT, RIGHT, ACROSS, AWAY = box(-0.45, -0.3), box(0.3, 0.45), box(-0.4, 0.4, 0.03), box(-0.05, 0.05, 0.02)


def art():
    return layers["Art"]


def bow():
    """Two halves that meet in one point, one shape."""
    layer = layers.active
    layer.name = "Art"
    layer.add_curve([(-0.6, -0.2), (-0.1, -0.2), (0, 0), (-0.1, 0.2), (-0.6, 0.2)], closed=True, fill=True)
    layer.add_curve([(0.6, 0.2), (0.1, 0.2), (0, 0), (0.1, -0.2), (0.6, -0.2)], closed=True, fill=True)
    ops.mesh.select_none()
    layer.select_points([2, 7])
    assert ops.mesh.merge() == DONE and layer.shape_count == 1


def apart():
    """The same with a gap between the two, one shape."""
    layer = layers.active
    layer.name = "Art"
    layer.add_curve([(-0.6, -0.2), (-0.1, -0.2), (-0.1, 0.2), (-0.6, 0.2)], closed=True, fill=True)
    layer.add_curve([(0.6, 0.2), (0.1, 0.2), (0.1, -0.2), (0.6, -0.2)], closed=True, fill=True)
    ops.mesh.select_all()
    assert ops.mesh.join_fills() == DONE and layer.shape_count == 1


def scene(draw, *subs):
    """`draw`'s shape with `subs` under it: (points, Operation)."""
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.auto_key = True
    draw()
    parent = art().shape_ids[0]
    for points, op in subs:
        art().add_curve(points, closed=True, fill=True)
        new = str(art().shape_ids[-1])
        assert ops.mesh.shape_parent_set(shape=new, parent=str(parent)) == DONE
        assert op == "UNION" or ops.mesh.shape_op_set(shape=new, op=op) == DONE
    ops.mesh.select_none()
    return parent


def filled():
    """Where the shapes that are under none cover."""
    layer = art()
    roots = [s for s in range(layer.shape_count) if layer.shape_style(s)["parent"] < 0]
    roots = [s for s in roots if not layer.evaluated_shape(s)["tree_empty"]]
    return [at for at in GRID if any(layer.evaluated_shape(s, at)["contains"] for s in roots)]


def changed(before, beside=-1):
    """The places filled that weren't, or no longer are, further than `beside` from the middle."""
    now = set(filled())
    return [at for at in GRID if (at in before) != (at in now) and abs(at[0]) > beside]


def tree():
    """Each shape under none by the Operations under it."""
    layer = art()
    styles = [layer.shape_style(s) for s in range(layer.shape_count)]
    return sorted([[c["op"] for c in styles if c["parent"] == s] for s, style in enumerate(styles) if style["parent"] < 0])


def middle():
    ops.mesh.select_none()
    art().select_points([i for i, p in enumerate(art().points) if math.hypot(p[0], p[1]) < 0.01])


def delete_point():
    middle()
    assert ops.mesh.delete_points() == DONE


def delete_key():
    middle()
    assert ops.mesh.delete() == DONE


def separate():
    ops.mesh.select_none()
    layer = art()
    layer.select_points(list(range(8)))
    return ops.mesh.separate_fills()


SCENES = [
    # What is under the shape, and under its parts after.
    ([(LEFT, "SUBTRACT"), (RIGHT, "SUBTRACT")], [["SUBTRACT"], ["SUBTRACT"]]),
    ([(LEFT, "EXCLUDE"), (RIGHT, "EXCLUDE")], [["EXCLUDE"], ["EXCLUDE"]]),
    ([(RIGHT, "SUBTRACT")], [[], ["SUBTRACT"]]),
    ([(LEFT, "SUBTRACT")], [[], ["SUBTRACT"]]),
    ([(LEFT, "INTERSECT")], [["INTERSECT"], ["INTERSECT"]]),
    ([(ACROSS, "INTERSECT"), (RIGHT, "SUBTRACT")], [["INTERSECT"], ["INTERSECT", "SUBTRACT"]]),
    ([(ACROSS, "SUBTRACT")], [["SUBTRACT"], ["SUBTRACT"]]),
    # On what another adds to a part, well off the part itself: with that part.
    ([(box(0.5, 0.9), "UNION"), (box(0.8, 0.85, 0.03), "SUBTRACT")], [[], ["UNION", "SUBTRACT"]]),
]
for draw, run in ((bow, delete_point), (bow, delete_key), (apart, separate)):
    for subs, after in SCENES:
        about = (run.__name__, [op for _, op in subs])
        scene(draw, *subs)
        before, ids, count = filled(), art().shape_ids, art().point_count
        run()
        off = changed(before)
        # (Deleted, the point leaves its two corners cut.)
        off = [at for at in off if run is separate or abs(at[0]) > 0.11]
        assert not off, (about, "shows otherwise at", off[:4])
        assert tree() == after, (about, tree())
        layer = art()
        used = [p for c in range(layer.curve_count) for p in {q["point"] if isinstance(q, dict) else q[0] for q in layer.shown()[1][c][0]}]
        assert len(used) == len(set(used)), (about, "no two on the same points", used)
        assert ops.ed.undo() == DONE
        assert art().shape_ids == ids and art().point_count == count and filled() == before, (about, "undone")
        assert ops.ed.redo() == DONE and tree() == after, (about, "redone")

# --- Something added across both keeps them one shape; Separate Fills, asked to, leaves an added one with the first ------------------
for op in ("UNION", "EXCLUDE"):
    scene(bow, (ACROSS, op), (RIGHT, "SUBTRACT"))
    before = filled()
    delete_point()
    assert not changed(before, beside=0.11), op
    assert tree() == [[op, "SUBTRACT"]], (op, tree())
scene(apart, (ACROSS, "UNION"))
before = filled()
assert separate() == DONE and filled() == before and tree() == [[], ["UNION"]], tree()
scene(apart, (ACROSS, "EXCLUDE"))
before = filled()
assert separate() == {'CANCELLED'} and filled() == before and tree() == [["EXCLUDE"]], tree()

# --- An Intersect that falls in two stays one: two would leave nothing of what they are under ------------------------------------------
ops.wm.read_homefile(confirmed="1")
doc.frame_current = 0
bow()
art().add_curve(box(-0.7, 0.7, 0.28), closed=True, fill=True)
inner, outer = art().shape_ids
assert ops.mesh.shape_parent_set(shape=str(inner), parent=str(outer)) == DONE
assert ops.mesh.shape_op_set(shape=str(inner), op="INTERSECT") == DONE
before = filled()
delete_point()
assert tree() == [["INTERSECT"]] and not changed(before, beside=0.11), tree()

# --- The copy is as the one it is of: its look, eye, Smoothing with its keys, the shapes under it, a driver -----------------------------
parent = scene(bow, (ACROSS, "SUBTRACT"))
hole = art().shape_ids[1]
assert ops.mesh.shape_smoothing_set(shape=str(hole), value="0.02") == DONE
art().set_shape_style(1, fill=(0.1, 0.8, 0.2, 1.0))
art().add_curve(box(-0.35, -0.3, 0.01), closed=True, fill=True)
under = art().shape_ids[-1]
assert ops.mesh.shape_parent_set(shape=str(under), parent=str(hole)) == DONE
assert ops.mesh.shape_op_set(shape=str(under), op="SUBTRACT") == DONE
doc.frame_current = 10
wm.set_edit_mode("POSE")
assert ops.mesh.shape_smoothing_set(shape=str(hole), value="0.04") == DONE
doc.frame_current = 0
wm.set_edit_mode("EDIT")
assert ops.anim.driver_add(layer=str(art().id), path="shapes[%d].line_width" % hole, expression="frame") == DONE
before = filled()
delete_point()
assert not changed(before, beside=0.11), "with a shape under it"
layer = art()
styles = [layer.shape_style(s) for s in range(layer.shape_count)]
holes = [s for s, style in enumerate(styles) if style["parent"] >= 0 and styles[style["parent"]]["parent"] < 0]
assert len(holes) == 2 and {styles[s]["parent"] for s in holes} == {s for s, x in enumerate(styles) if x["parent"] < 0}, styles
assert sorted(x["parent"] for x in styles if x["parent"] in holes) == sorted(holes), "each with the shape under it"
for frame, smoothing in ((0, 0.02), (10, 0.04)):
    doc.frame_current = frame
    for s in holes:
        style = art().shape_style(s)
        assert abs(style["smoothing"] - smoothing) < 1e-5 and abs(style["fill"][1] - 0.8) < 1e-5, (frame, style)
        assert abs(style["line_width"] - frame / 540) < 1e-5, (frame, "driven", style["line_width"])
doc.frame_current = 0
targets = {d["target"]["path"] for d in oanim.data.drivers}
assert targets == {"shapes[%d].line_width" % art().shape_ids[s] for s in holes}, targets

# --- A closed eye goes along, and what is hidden holds nothing together ------------------------------------------------------------------
scene(bow, (ACROSS, "UNION"))
assert ops.mesh.shape_show_set(shape=str(art().shape_ids[1])) == DONE and not art().shape_style(1)["shown"]
delete_point()
assert tree() == [[], ["UNION"]], tree()
scene(bow, (ACROSS, "SUBTRACT"))
assert ops.mesh.shape_show_set(shape=str(art().shape_ids[1])) == DONE
delete_point()
assert tree() == [["SUBTRACT"], ["SUBTRACT"]]
assert all(not art().shape_style(s)["shown"] for s in range(art().shape_count) if art().shape_style(s)["parent"] >= 0)

# --- A hole that is over the left half now and over the right one on frame 10 --------------------------------------------------------------
scene(bow, (LEFT, "SUBTRACT"))
doc.frame_current = 10
wm.set_edit_mode("POSE")
ops.mesh.select_none()
hole = [i for i, p in enumerate(art().points) if i >= art().point_count - 4]
art().select_points(hole)
assert ops.mesh.translate(move_x="0.75", move_y="0") == DONE
shown = {}
for frame in (0, 10):
    doc.frame_current = frame
    shown[frame] = filled()
doc.frame_current = 0
wm.set_edit_mode("EDIT")
delete_point()
assert tree() == [["SUBTRACT"], ["SUBTRACT"]], tree()
for frame in (0, 10):
    doc.frame_current = frame
    assert not changed(shown[frame], beside=0.11), ("on frame", frame)

# --- With Mirror X, a shape and its image each fall in two --------------------------------------------------------------------------------
ops.wm.read_homefile(confirmed="1")
doc.frame_current = 0
layers.active.name = "Art"
for side in (1, -1):
    first = art().point_count
    up = [(0.1, 0.0), (0.4, 0.0), (0.4, 0.25), (0.25, 0.3), (0.1, 0.25)]
    down = [(0.1, 0.6), (0.4, 0.6), (0.4, 0.35), (0.25, 0.3), (0.1, 0.35)]
    for points in (up, down):
        art().add_curve([(side * x, y - 0.3) for x, y in points], closed=True, fill=True)
    ops.mesh.select_none()
    art().select_points([first + 3, first + 8])
    assert ops.mesh.merge() == DONE
    parent = [i for i in art().shape_ids][-1]
    for y in (-0.17, 0.17):
        art().add_curve([(side * 0.25 + x, y + z) for x, z in box(-0.02, 0.02, 0.01)], closed=True, fill=True)
        new = str(art().shape_ids[-1])
        assert ops.mesh.shape_parent_set(shape=new, parent=str(parent)) == DONE
        assert ops.mesh.shape_op_set(shape=new, op="SUBTRACT") == DONE
assert tree() == [["SUBTRACT", "SUBTRACT"]] * 2, tree()
assert ops.layer.mirror_x_set(on="1") == DONE
ops.mesh.select_none()
art().select_points([i for i, p in enumerate(art().points) if math.hypot(p[0] - 0.25, p[1]) < 0.01])
assert ops.mesh.delete_points() == DONE
assert sum(tree(), []) == ["SUBTRACT"] * 4 and all(len(t) <= 1 for t in tree()), tree()

print("split sub shapes: ok")
