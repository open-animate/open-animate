"""Merge (M): the selected points into one at their middle, or those within a distance of one another; curves run
through the kept point, a segment between two merged points goes, and shapes that met only there become one.

Run with:  OpenAnimate --background --python tests/test_merge.py
"""

import oanim

ops = oanim.ops
layers = oanim.data.layers


def close(a, b, eps=1e-5):
    return abs(a[0] - b[0]) < eps and abs(a[1] - b[1]) < eps


def new_layer(name):
    ops.layer.new()
    layer = layers.active
    layer.name = name
    return layer


# M on a drawing opens the Merge menu (on a bone layer Move to Bone Collection has the key).
strokes = new_layer("Strokes")
strokes.add_curve([(0.0, 0.0), (1.0, 0.0)])
strokes.add_curve([(1.2, 0.0), (2.0, 0.5)])
assert strokes.shape_count == 2
strokes.select_points([1])
assert oanim.wm.event_simulate("M", area="Viewport"), "M is taken"
ops.mesh.select_none()

# Two strokes' ends: one point at their middle, the two curves joined into one there, their two lines one shape.
strokes.select_points([1, 2])
assert ops.mesh.merge() == {'FINISHED'}
assert strokes.point_count == 3 and strokes.curve_count == 1, (strokes.point_count, strokes.curve_count)
assert strokes.curve_points(0) == [0, 1, 2], strokes.curve_points(0)
assert any(close(p[:2], (1.1, 0.0)) for p in strokes.points), strokes.points
assert strokes.shape_count == 1, strokes.shapes
assert strokes.shape_runs(0) == [[(0, 0), (0, 1)]], ("the one shape has both strokes", strokes.shape_runs(0))
ops.ed.undo()
assert strokes.point_count == 4 and strokes.shape_count == 2, "undo brings both back"
ops.mesh.select_none()

# Two neighbours on one curve: the segment between them goes, the curve and its shape carry on across.
line = new_layer("Line")
line.add_curve([(0.0, 0.0), (1.0, 0.0), (1.05, 0.0), (2.0, 0.0)])
line.select_points([1, 2])
assert ops.mesh.merge() == {'FINISHED'}
assert line.point_count == 3 and line.curve_count == 1 and line.shape_count == 1
assert close(line.points[1][:2], (1.025, 0.0)), line.points
assert len(line.shapes[0][1]) == 1, ("one run of segments", line.shapes)
ops.mesh.select_none()

# Merge by Distance: only the points within the distance of one another (a closed square's stacked corner), the
# fill and its outline (both on all of them) staying as they are.
square = new_layer("Square")
square.add_curve([(0, 0), (1, 0), (1, 1), (1, 1.0005), (0, 1)], closed=True, fill=True)
shapes_before = square.shape_count
ops.mesh.select_all()
assert ops.mesh.merge_by_distance(distance="0.01") == {'FINISHED'}
assert square.point_count == 4, square.points
assert square.shape_count == shapes_before, square.shapes
assert any(close(p[:2], (1.0, 1.00025)) for p in square.points), square.points
assert square.shape_style(0)["has_fill"]
# Nothing that close: nothing changes.
before = square.point_count
assert ops.mesh.merge_by_distance(distance="0.01") == {'FINISHED'}
assert square.point_count == before
ops.mesh.select_none()

# Two boxes each opened by Delete Edges, an end of one merged with an end of the other (the user's case): one curve
# through the merged point, which has two handles, not each end's pair (the ends' outer handles have no segment, and
# welded they showed as a third handle).
def handle_ways(layer, point):
    """The ways the handles at `point` point, over every curve through it (each way once)."""
    ways = set()
    pos = layer.points[point][:2]
    for c in range(layer.curve_count):
        for k, p in enumerate(layer.curve_points(c)):
            if p != point:
                continue
            _, h_in, h_out = layer.curve_handles(c)[k]
            for h in (h_in, h_out):
                d = (h[0] - pos[0], h[1] - pos[1])
                n = (d[0] ** 2 + d[1] ** 2) ** 0.5
                if n > 1e-6:
                    ways.add((round(d[0] / n, 3), round(d[1] / n, 3)))
    return ways


def point_at(layer, where):
    return next(i for i, p in enumerate(layer.points) if close(p[:2], where, 1e-4))


boxes = new_layer("Boxes")
assert boxes.add_primitive("BOX", [(0.0, 0.0), (1.0, 1.0)])
assert boxes.add_primitive("BOX", [(1.5, 0.0), (2.5, 1.0)])
ops.mesh.select_none()
boxes.select_points([point_at(boxes, (1.0, 0.0)), point_at(boxes, (1.0, 1.0)), point_at(boxes, (1.5, 0.0)),
                     point_at(boxes, (1.5, 1.0))])
assert ops.mesh.delete_edges() == {'FINISHED'}
assert boxes.curve_count == 2 and boxes.point_count == 8, (boxes.curve_count, boxes.point_count)


def end_way(layer, point):
    """The way the handle into its curve points at an open end `point` (its handle out at a first point, in at a
    last), as handle_ways rounds it."""
    for c in range(layer.curve_count):
        pts = layer.curve_points(c)
        for k in (0, len(pts) - 1):
            if pts[k] == point:
                _, h_in, h_out = layer.curve_handles(c)[k]
                h = h_out if k == 0 else h_in
                pos = layer.points[point][:2]
                d = (h[0] - pos[0], h[1] - pos[1])
                n = (d[0] ** 2 + d[1] ** 2) ** 0.5
                return (round(d[0] / n, 3), round(d[1] / n, 3))


kept_ways = {end_way(boxes, point_at(boxes, (1.0, 1.0))), end_way(boxes, point_at(boxes, (1.5, 1.0)))}
ops.mesh.select_none()
boxes.select_points([point_at(boxes, (1.0, 1.0)), point_at(boxes, (1.5, 1.0))])
assert ops.mesh.merge() == {'FINISHED'}
assert boxes.point_count == 7 and boxes.curve_count == 1, (boxes.point_count, boxes.curve_count)
merged = point_at(boxes, (1.25, 1.0))
assert boxes.curve_points(0).count(merged) == 1, boxes.curve_points(0)
assert boxes.curve_points(0)[0] != merged and boxes.curve_points(0)[-1] != merged, "the merged point is inside the curve"
assert handle_ways(boxes, merged) == kept_ways, ("the merged point keeps each end's handle into its curve",
                                                handle_ways(boxes, merged), kept_ways)
assert boxes.shape_count == 1 and len(boxes.shape_runs(0)) == 1, ("one line through it", boxes.shape_runs(0))
# The other points keep their handles.
for where in [(0.0, 0.0), (0.0, 1.0), (2.5, 0.0), (2.5, 1.0)]:
    assert len(handle_ways(boxes, point_at(boxes, where))) == 2, where
# The other two ends merged too: both ends of the one curve, which goes round now, a loop.
ops.mesh.select_none()
boxes.select_points([point_at(boxes, (1.0, 0.0)), point_at(boxes, (1.5, 0.0))])
assert ops.mesh.merge() == {'FINISHED'}
assert boxes.point_count == 6 and boxes.curve_count == 1, (boxes.point_count, boxes.curve_count)
assert len(boxes.curve_points(0)) == 6, boxes.curve_points(0)
assert len(handle_ways(boxes, point_at(boxes, (1.25, 0.0)))) == 2, handle_ways(boxes, point_at(boxes, (1.25, 0.0)))
assert boxes.shape_count == 1 and len(boxes.shape_runs(0)) == 1, boxes.shape_runs(0)
ops.mesh.select_none()

# An end merged with a point a curve runs through stays a weld: a branch, both curves kept.
branch = new_layer("Branch")
branch.add_curve([(0.0, 0.0), (1.0, 0.0), (2.0, 0.0)])
branch.add_curve([(1.0, 0.05), (1.0, 1.0)])
branch.select_points([1, 3])
assert ops.mesh.merge() == {'FINISHED'}
assert branch.point_count == 4 and branch.curve_count == 2, (branch.point_count, branch.curve_count)
ops.mesh.select_none()

# One point alone can't merge.
square.select_points([0])
assert ops.mesh.merge() == {'CANCELLED'}
print("Merge tests passed")

# --- With X mirror editing each side merges by itself: a line's two ends don't meet --------------------------------------
# A mouth: two lines whose ends nearly touch, each corner's two points far closer together than the lookup's reach.
ops.wm.read_homefile(confirmed="1")
layers = oanim.data.layers
ops.layer.new()
lips = layers.active
lips.add_curve([(0.05, 0.3), (0.0, 0.28), (-0.05, 0.3)])
lips.add_curve([(0.05, 0.2999), (0.0, 0.285), (-0.05, 0.2999)])
oanim.wm.set_mirror_editing(True)
lips.select_points([0, 3])
assert ops.mesh.merge() == {'FINISHED'}
assert oanim.wm.banner_report()[3] == "Removed 2 points", oanim.wm.banner_report()
assert lips.point_count == 4, lips.point_count
where = [tuple(p[:2]) for p in lips.points]
assert abs(where[0][0] - 0.05) < 1e-4, ("the right corner stays on the right", where)
assert abs(where[2][0] + 0.05) < 1e-4 or abs(where[3][0] + 0.05) < 1e-4, ("and the left on the left", where)
assert sorted(p[2] for p in lips.points) == [False, False, False, True], "the images aren't left selected"
# Both corners merged, the two lips are one curve round the mouth, each corner a point of two handles.
assert lips.curve_count == 1 and len(lips.wires) == 1 and len(lips.wires[0]) == 4,     lips.wires

# Picked on both sides by hand: they meet, as asked.
ops.layer.new()
both = layers.active
both.add_curve([(1.0, 0.0), (0.0, 1.0), (-1.0, 0.0)])
both.select_points([0, 2])
assert ops.mesh.merge() == {'FINISHED'}
assert both.point_count == 2 and abs(both.points[0][0]) < 1e-4, [p[:2] for p in both.points]

# One point picked with its image nowhere to merge with: nothing to do on either side.
ops.layer.new()
one = layers.active
one.add_curve([(1.0, 0.0), (0.0, 1.0), (-1.0, 0.0)])
one.select_points([0])
assert ops.mesh.merge() == {'CANCELLED'}
assert one.point_count == 3 and [p[2] for p in one.points] == [True, False, False], "the selection is as it was"
oanim.wm.set_mirror_editing(False)
