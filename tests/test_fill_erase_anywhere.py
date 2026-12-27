"""The Fill Eraser erases whatever it touches: a stroke started on empty space cuts every shown filled shape it crosses,
each worked as one started on it would be (its points kept where its outline doesn't change; one cut all away goes);
Selected Only keeps to the selected ones; a stroke touching no fill erases nothing.

Run with:  OpenAnimate --background --python tests/test_fill_erase_anywhere.py
"""

import oanim

ops = oanim.ops
wm = oanim.wm
doc = oanim.data.document
pixel = 2.0 / doc.height


def samples(path, count=80, seconds=0.5, pressure=1.0):
    rows = []
    for i in range(count):
        u = i / (count - 1)
        x, y = path(u)
        rows.append("%f,%f,%f,%f" % (x, y, pressure, u * seconds))
    return ";".join(rows)


def stroke(path):
    return ops.draw.stroke(samples=samples(path), pixel=pixel)


def line(ax, ay, bx, by):
    return lambda u: (ax + (bx - ax) * u, ay + (by - ay) * u)


def covers(layer, shape, x, y):
    return layer.shape_contains(shape, (x, y))


def two_boxes():
    """Two boxes side by side (left at x -0.5, right at x 0.5), the eraser 0.1 wide."""
    assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
    layer = oanim.data.layers.active
    assert ops.mesh.primitive_box_add(x=-0.5, y=0.0, width=0.4, height=0.4, fill="1") == {'FINISHED'}
    assert ops.mesh.primitive_box_add(x=0.5, y=0.0, width=0.4, height=0.4, fill="1") == {'FINISHED'}
    assert layer.shape_count == 2
    ops.mesh.select_none()
    ops.wm.tool_draw(mode="FILL_ERASER")
    wm.set_draw(fill_size=0.1, erase_selected=False)
    return layer


def which(layer, x):
    return [s for s in range(layer.shape_count) if covers(layer, s, x, 0.15)][0]


# --- Started on empty space, across both boxes: both cut
layer = two_boxes()
assert stroke(line(-1.0, 0.0, 1.0, 0.0)) == {"FINISHED"}
assert layer.shape_count == 2, layer.shape_count
assert not any(covers(layer, s, -0.5, 0.0) for s in range(2)), "the left box cut"
assert not any(covers(layer, s, 0.5, 0.0) for s in range(2)), "the right box cut"
assert covers(layer, which(layer, -0.5), -0.5, 0.15) and covers(layer, which(layer, 0.5), 0.5, 0.15), "cut, not gone"

# --- Started outside, ending inside one: that one cut
layer = two_boxes()
assert stroke(line(-1.0, 0.0, -0.5, 0.0)) == {"FINISHED"}
assert not any(covers(layer, s, -0.6, 0.0) for s in range(2))
assert any(covers(layer, s, 0.5, 0.0) for s in range(2)), "the other box as it was"

# --- Touching no fill: nothing erased
layer = two_boxes()
points = layer.point_count
assert stroke(line(-1.0, 0.6, 1.0, 0.6)) == {"CANCELLED"}
assert layer.shape_count == 2 and layer.point_count == points

# --- A box crossed all the way over goes
layer = two_boxes()
wm.set_draw(fill_size=0.9)
assert stroke(line(-1.0, 0.0, -0.1, 0.0)) == {"FINISHED"}
assert layer.shape_count == 1 and covers(layer, 0, 0.5, 0.0), "the left box all erased, the right kept"

# --- Selected Only, started on empty space: only the selected box
layer = two_boxes()
layer.select_points([p for p in range(layer.point_count) if layer.points[p][0] > 0.0], True)
wm.set_draw(erase_selected=True)
assert stroke(line(-1.0, 0.0, 1.0, 0.0)) == {"FINISHED"}
assert any(covers(layer, s, -0.5, 0.0) for s in range(layer.shape_count)), "the unselected left box as it was"
assert not any(covers(layer, s, 0.5, 0.0) for s in range(layer.shape_count)), "the selected right box cut"
wm.set_draw(erase_selected=False)

print("fill_erase_anywhere: ok")
