"""Deleting or merging points keeps the shape on the lines that are left. A shape with Fill on went as soon as it lost
a segment, even one whose outline never went all the way round (it only drew as a line), and its lines stayed with
nothing drawing them. Now a shape goes only with its last segment, and its Fill stays on: closing the outline again
fills it.

Run with:  OpenAnimate --background --python tests/test_shape_kept_on_delete.py
"""

import oanim

ops = oanim.ops
layers = oanim.data.layers

BEND = [(0.0, 0.0), (1.0, 0.0), (1.4, 0.6), (1.0, 1.0), (0.0, 1.0)]


def new_layer(points, closed=False):
    """A layer with one line of those points, Fill on."""
    ops.layer.new()
    layer = layers.active
    layer.add_curve(points, closed=closed, fill=closed)
    layer.set_shape_style(0, has_fill=True, has_outline=True)
    assert layer.shape_count == 1 and layer.shape_style(0)["has_fill"]
    return layer


def pick(layer, points):
    ops.mesh.select_none()
    layer.select_points(points)


def segments(layer):
    return sum(c - 1 for c in [len(points) for points, closed in layer.shown()[1]])


def kept(layer, what, name):
    """Its one shape is still there, Fill on, over all its lines (none closed)."""
    assert layer.shape_count == 1, (what, layer.shape_count)
    assert layer.shapes[0][0] == name, (what, layer.shapes)
    assert layer.shape_style(0)["has_fill"], (what, "Fill went off")
    points, closed = layer.shape_outline(0, 1)
    assert not closed and len(points) >= segments(layer) + 1, (what, points, closed)


# --- An end deleted, by Delete and by the X menu's Points ---------------------------------------------------------------
for delete in (ops.mesh.delete, ops.mesh.delete_points):
    for gone in ([4], [0], [0, 4], [3, 4]):
        layer = new_layer(BEND)
        name = layer.shapes[0][0]
        pick(layer, gone)
        assert delete() == {'FINISHED'}
        assert layer.point_count == 5 - len(gone), layer.point_count
        kept(layer, ("deleted", gone), name)
        ops.ed.undo()
        layer = layers.active
        assert layer.point_count == 5 and layer.shape_count == 1, "undo brings the points back"

# --- F closes what is left: it fills again --------------------------------------------------------------------------------
layer = new_layer(BEND)
pick(layer, [4])
assert ops.mesh.delete() == {'FINISHED'}
pick(layer, [0, 3])
assert ops.mesh.make_segment() == {'FINISHED'}
assert layer.shape_count == 1 and layer.shape_outline(0, 1)[1], layer.shapes
assert layer.shape_style(0)["has_fill"]

# --- Points merged at an end: the segment between them goes, not the shape --------------------------------------------
layer = new_layer(BEND)
name = layer.shapes[0][0]
pick(layer, [3, 4])
assert ops.mesh.merge() == {'FINISHED'}
assert layer.point_count == 4, layer.point_count
kept(layer, "merged", name)

layer = new_layer(BEND + [(-0.001, 1.0), (-0.002, 1.001)])
name = layer.shapes[0][0]
pick(layer, list(range(7)))
assert ops.mesh.merge_by_distance(distance="0.01") == {'FINISHED'}
assert layer.point_count == 5, layer.point_count
kept(layer, "merged by distance", name)

# --- A loop down to two points is a line, still drawn; its last segment takes the shape with it ---------------------------
layer = new_layer(BEND[:3], closed=True)
name = layer.shapes[0][0]
pick(layer, [2])
assert ops.mesh.delete() == {'FINISHED'}
kept(layer, "down to a line", name)
pick(layer, [1])
assert ops.mesh.delete() == {'FINISHED'}
assert layer.shape_count == 0 and layer.curve_count == 0, "nothing left for it"

print("Shapes kept when points go: ok")
