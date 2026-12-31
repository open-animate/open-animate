"""Join Fills (and F on whole loops) keeps every fill's sub shapes: each fill's holes stay holes, under the one shape they are
now part of, in the order they were in, with what is under them, their looks, what drives them and what a live copy has
of its own. Picked with their fill they go along with it rather than being loops of it. A fill with an Intersect under it
stays apart, as that would cut the others too, which is said. So it is with Mirror X's image and for what Separate Fills
took apart. Undo gives the fills back.

Run with:  OpenAnimate --background --python tests/test_join_fills_sub_shapes.py
"""

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
DONE, STOPPED = {'FINISHED'}, {'CANCELLED'}
GRID = [(-0.7 + 0.05 * i + 0.003, -0.3 + 0.05 * j + 0.004) for i in range(29) for j in range(13)]


def art():
    return layers["Art"]


def box(x0, x1, y=0.05, at=0.0):
    """(Its smooth corners take it further out.)"""
    return [(x0, at - y), (x1, at - y), (x1, at + y), (x0, at + y)]


def add(points, parent=None, op=None):
    art().add_curve(points, closed=True, fill=True)
    new = art().shape_ids[-1]
    if parent is not None:
        assert ops.mesh.shape_parent_set(shape=str(new), parent=str(parent)) == DONE
        assert op == "UNION" or ops.mesh.shape_op_set(shape=str(new), op=op) == DONE
    return new


def fills(left="SUBTRACT", right="SUBTRACT"):
    """Two fills (points 0-3 and 4-7), each with a sub shape."""
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.auto_key = True
    layers.active.name = "Art"
    a, b = add(box(-0.6, -0.1, 0.2)), add(box(0.1, 0.6, 0.2))
    under = [add(box(-0.45, -0.3), a, left), add(box(0.3, 0.45), b, right)]
    return [a, b], under


def pick(points):
    ops.mesh.select_none()
    art().select_points(list(points))


def filled(name="Art"):
    layer = layers[name]
    roots = [s for s in range(layer.shape_count) if layer.shape_style(s)["parent"] < 0]
    roots = [s for s in roots if not layer.evaluated_shape(s)["tree_empty"]]
    return [at for at in GRID if any(layer.evaluated_shape(s, at)["contains"] for s in roots)]


def under(shape):
    """The ids of the sub shapes of `shape`, in order."""
    ids = art().shape_ids
    return [i for k, i in enumerate(ids) if art().shape_style(k)["parent"] >= 0 and ids[art().shape_style(k)["parent"]] == shape]


def tops():
    return [i for k, i in enumerate(art().shape_ids) if art().shape_style(k)["parent"] < 0]


# --- Each keeps its hole, whichever way they are joined and whatever else is picked --------------------------------------
for join in (ops.mesh.join_fills, ops.mesh.make_segment):
    for points in (range(8), range(16)):
        for left, right in (("SUBTRACT", "SUBTRACT"), ("SUBTRACT", "UNION"), ("EXCLUDE", "SUBTRACT")):
            (a, b), subs = fills(left, right)
            if right == "UNION":
                # Added beside it, not inside.
                pick(range(12, 16))
                assert ops.mesh.translate(move_x="0.22", move_y="0") == DONE
            before, ids = filled(), art().shape_ids
            pick(points)
            assert join() == DONE, (left, right)
            assert filled() == before, (left, right, len(points))
            assert tops() == [a] and under(a) == subs, (left, right, tops(), under(a))
            assert [art().shape_style(art().shape_ids.index(s))["op"] for s in subs] == [left, right]
            assert ops.ed.undo() == DONE and art().shape_ids == ids and filled() == before and under(b) == subs[1:]

# --- Taken apart and joined again ---------------------------------------------------------------------------------------
fills()
before = filled()
pick(range(8))
assert ops.mesh.join_fills() == DONE
for _ in range(2):
    pick(range(8))
    assert ops.mesh.separate_fills() == DONE and len(tops()) == 2 and filled() == before
    pick(range(8))
    assert ops.mesh.join_fills() == DONE and len(tops()) == 1 and filled() == before
    assert len(under(tops()[0])) == 2

# --- What is under a sub shape, its look, a driver and a live copy's own look go with it ----------------------------------
(a, b), subs = fills()
inner = add(box(0.35, 0.4, 0.02), subs[1], "SUBTRACT")
art().set_shape_style(art().shape_ids.index(subs[1]), fill=(0.1, 0.8, 0.2, 1.0))
assert ops.anim.driver_add(layer=str(art().id), path="shapes[%d].line_width" % subs[1], expression="frame") == DONE
assert ops.layer.make_reference() == DONE
layers.active.name = "Copy"
layers["Copy"].set_shape_style(layers["Copy"].shape_ids.index(b), fill=(0.2, 0.3, 0.9, 1.0))
doc.frame_current = 4
doc.frame_current = 0
before, copied = filled(), filled("Copy")
ops.layer.select_none()
layers.active = layers["Art"]
layers["Art"].selected = True
pick(range(8))
assert ops.mesh.join_fills() == DONE
assert filled() == before and filled("Copy") == copied
assert under(a) == subs and under(subs[1]) == [inner]
at = art().shape_ids.index(subs[1])
assert abs(art().shape_style(at)["fill"][1] - 0.8) < 1e-5
assert [d["target"]["path"] for d in oanim.data.drivers] == ["shapes[%d].line_width" % subs[1]]
doc.frame_current = 5
assert abs(art().shape_style(at)["line_width"] - 5 / 540) < 1e-5

# --- An Intersect: its fill stays apart, and is said to ---------------------------------------------------------------------
for join in (ops.mesh.join_fills, ops.mesh.make_segment):
    (a, b), subs = fills(right="INTERSECT")
    before, ids, steps = filled(), art().shape_ids, len(wm.undo_history()[0])
    pick(range(8))
    # (A step of its own, before.)
    doc.frame_current = 2
    doc.frame_current = 0
    steps = len(wm.undo_history()[0])
    assert join() == STOPPED
    assert "Intersect" in wm.banner_report()[3], wm.banner_report()
    assert filled() == before and art().shape_ids == ids and under(b) == subs[1:]
    assert len(wm.undo_history()[0]) == steps
(a, b), subs = fills(right="INTERSECT")
c = add(box(-0.3, 0.3, 0.02, 0.5))
before = filled()
ops.mesh.select_all()
assert ops.mesh.join_fills() == DONE
assert "Intersect" in wm.banner_report()[3] and filled() == before
assert tops() == [a, b] and under(a) == subs[:1] and under(b) == subs[1:], (tops(), a, b, c)

# --- Only a fill and what is under it picked: its loops, as before ------------------------------------------------------------
(a, b), subs = fills()
before = filled()
pick(list(range(4)) + list(range(8, 12)))
assert ops.mesh.join_fills() == DONE and filled() == before and tops() == [a, b] and not under(a)

# --- With Mirror X, the image too ---------------------------------------------------------------------------------------------
ops.wm.read_homefile(confirmed="1")
doc.frame_current = 0
layers.active.name = "Art"
for side in (1, -1):
    for y in (-0.24, 0.24):
        body = add(box(side * 0.1, side * 0.6, 0.08, y))
        add(box(side * 0.3, side * 0.45, 0.04, y), body, "SUBTRACT")
before = filled()
assert ops.layer.mirror_x_set(on="1") == DONE
pick([i for i, p in enumerate(art().points) if p[0] > 0 and (abs(p[0] - 0.1) < 0.01 or abs(p[0] - 0.6) < 0.01)])
assert ops.mesh.join_fills() == DONE
assert len(tops()) == 2 and [len(under(t)) for t in tops()] == [2, 2], (tops(), [under(t) for t in tops()])
assert filled() == before

print("Join Fills keeps sub shapes: ok")
