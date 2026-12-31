"""Points put into a moving line in Pose, on a frame its last keys play over again (Cycle), key nothing there: a key would stop
the loop, the whole drawing's. Subdivide, a point added, F between a line's two ends or two lines' ends, whose new segment is
straight on every pose, Extrude and its move, and with Mirror X the image of what is pasted, duplicated or extruded. So too
where only some of the drawing loops. Between two poses, what the keys don't give is still keyed.

Run with:  OpenAnimate --background --python tests/test_new_points_key_nothing.py
"""

import math

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
DONE = {'FINISHED'}


class Step(oanim.types.Operator):
    """An undo step of what a script did, as E's own is."""
    idname = "test.step"
    label = "Step"

    def execute(self, context):
        layers.active.name = layers.active.name
        return DONE


oanim.utils.register_class(Step)


def paths(layer):
    out = ["points[%d].%s" % (i, what) for i in range(layer.point_count) for what in ("pos", "radius")]
    for c in range(layer.curve_count):
        out += ["curves[%d].points[%d].%s" % (c, i, what) for i in range(len(layer.curve_points(c)))
                for what in ("handle_in", "handle_out")]
    return out


def keyed_on(layer, frame):
    return [p for p in paths(layer) if frame in [k["frame"] for k in layer.keyframes(p)]]


def scene(cycle):
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.auto_key = True
    layer = layers.active
    layer.add_curve([(-0.6 + 0.24 * i, 0.2 * math.sin(i * 1.3)) for i in range(6)], fill=False)
    layer.add_curve([(0.7, -0.1), (0.8, -0.3), (0.6, -0.5)], fill=False)
    assert layer.key_whole_drawing
    for frame, angle in ((5, "25"), (10, "-20")):
        doc.frame_current = frame
        ops.mesh.select_all()
        assert ops.mesh.rotate(angle=angle) == DONE
    # One end goes off on its own.
    layer.set_point(0, (-0.7, -0.5))
    doc.frame_current = 0
    for path in paths(layer) if cycle else ():
        if 10 in [k["frame"] for k in layer.keyframes(path)]:
            layer.keyframe_set(path, 10, interp="CYCLE", cycle_back=10)
    ops.mesh.select_none()
    return layer


def subdivide(layer):
    ops.mesh.select_all()
    return ops.mesh.subdivide(number_cuts="1")


def split(layer):
    layer.split_segment(0, 2, 0.5)
    return DONE


def ends(layer):
    layer.select_points([0, 5])
    return ops.mesh.make_segment()


def two_lines(layer):
    layer.select_points([5, 6])
    return ops.mesh.make_segment()


def places(layer, frame, count=9):
    doc.frame_current = frame
    return [p[:2] for p in layer.points[:count]]


def extruded(layer):
    """E from a line's end, and its move."""
    layer.select_points([5])
    new = layer.extrude_selected()[0]
    layer.set_point(new, (0.75, 0.5))
    layer.extrude_align(new)
    return ops.test.step()


def paste(layer):
    layer.select_points(list(range(6)))
    ops.mesh.copy()
    return ops.mesh.paste(keyframes="1")


def duplicate(layer):
    layer.select_points(list(range(6)))
    return ops.mesh.duplicate_move()


def played(edit, frame, mirror=False, some=False):
    """What `edit` keyed on `frame`, and how far the points that were there are off on any frame since."""
    layer = scene(True)
    if some:
        # The first line stops at its last keys; only the other loops.
        for path in paths(layer):
            first = path.startswith("curves[0]") or (path.startswith("points[") and int(path[7]) < 6)
            if first and 10 in [k["frame"] for k in layer.keyframes(path)]:
                layer.keyframe_set(path, 10, interp="SMOOTH")
    if mirror:
        assert ops.layer.mirror_x_set(on="1") == DONE
    shown = range(0, 31)
    before = {f: places(layer, f) for f in shown}
    doc.frame_current = frame
    wm.set_edit_mode("POSE")
    count = layer.point_count
    assert edit(layer) == DONE, edit.__name__
    if mirror and edit in (paste, duplicate):
        assert layer.point_count == count + 12, (edit.__name__, "and its image", layer.point_count - count)
    doc.frame_current = 0
    return keyed_on(layer, frame), max(math.dist(p, q) for f in shown for p, q in zip(before[f], places(layer, f)))


for edit in (subdivide, split, ends, two_lines, extruded, paste, duplicate):
    for frame in (10, 13, 27):
        for how in ({}, {"mirror": True}, {"some": True}):
            keyed, off = played(edit, frame, **how)
            assert (frame == 10 or not keyed) and off < 1e-5, (edit.__name__, frame, how, "keyed", keyed, "off by", off)

# --- Between two poses: a line cut stays as it is there, keyed; E, a paste and a duplicate have nothing to key
for edit in (subdivide, split, ends):
    assert played(edit, 7)[0], (edit.__name__, "keyed as it shows")
for edit in (extruded, paste, duplicate):
    for mirror in (False, True):
        assert not played(edit, 7, mirror=mirror)[0], (edit.__name__, mirror)

# --- E from the end of a line that has its image on the other side: both go on, in line on every pose
for frame in (13, 7):
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.auto_key = True
    layer = layers.active
    for side in (1, -1):
        layer.add_curve([(side * x, y) for x, y in ((0.2, 0.1), (0.35, 0.3), (0.55, 0.35), (0.7, 0.2))], fill=False)
    assert ops.layer.mirror_x_set(on="1") == DONE
    for at, angle in ((5, "40"), (10, "-60")):
        doc.frame_current = at
        ops.mesh.select_none()
        layer.select_points([0, 1, 2, 3])
        assert ops.mesh.rotate(angle=angle) == DONE
    doc.frame_current = 0
    for path in paths(layer):
        if 10 in [k["frame"] for k in layer.keyframes(path)]:
            layer.keyframe_set(path, 10, interp="CYCLE", cycle_back=10)
    doc.frame_current = frame
    wm.set_edit_mode("POSE")
    ops.mesh.select_none()
    layer.select_points([3])
    new = layer.extrude_selected()[0]
    x, y = layer.points[3][:2]
    layer.set_point(new, (x + 0.2, y + 0.1))
    layer.extrude_align(new)
    assert ops.test.step() == DONE and layer.point_count == 10, "and its image"
    for f in (0, 5, 10, 17):
        doc.frame_current = f
        assert not keyed_on(layer, frame), (frame, keyed_on(layer, frame))
        points, curves = layer.shown()[:2]
        for curve in curves:
            end = next(p for p in curve[0] if p[0] in (3, 7))
            (ax, ay), (bx, by) = [(h[0] - points[end[0]][0], h[1] - points[end[0]][1]) for h in end[1:3]]
            bend = abs(ax * by - ay * bx) / (math.hypot(ax, ay) * math.hypot(bx, by))
            assert bend < 1e-3 and ax * bx + ay * by < 0.0, ("E on", frame, "a corner on", f, bend)
        right, left = [sorted(p[:2] for p in points if p[0] * side > 0) for side in (1, -1)]
        assert all(min(math.dist((-x, y), q) for q in left) < 1e-4 for x, y in right), ("the two sides on", f)

# --- F's new segment is straight on every pose, not only on the frame it was made on
for made_on in (0, 5, 7, 10):
    layer = scene(False)
    doc.frame_current = made_on
    wm.set_edit_mode("POSE")
    assert ends(layer) == DONE
    for f in (0, 5, 10):
        doc.frame_current = f
        points, curves = layer.shown()[:2]
        last, first = curves[0][0][-1], curves[0][0][0]
        (ax, ay), (bx, by) = points[last[0]][:2], points[first[0]][:2]
        for x, y in (last[2], first[1]):
            side = abs((x - ax) * (by - ay) - (y - ay) * (bx - ax)) / math.dist((ax, ay), (bx, by))
            assert side < 1e-3, ("made on", made_on, "leans on", f, side)

def halve(layer):
    """As the Knife does, a point alone."""
    layer.split_segment(0, 0, 0.5)
    return DONE


# --- Timed differently, the points either side: keyed where it was put between poses, not while they loop
for frame, keys, cut in ((13, False, subdivide), (3, True, subdivide), (13, False, halve), (3, True, halve)):
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.auto_key = True
    layer = layers.active
    layer.add_curve([(0.0, 0.0), (1.0, 0.0)], fill=False)
    doc.frame_current = 10
    layer.set_point(0, (0.0, 0.8))
    layer.set_point(1, (1.0, 0.8))
    layer.key_whole_drawing = False
    doc.frame_current = 6
    layer.set_point(1, (1.2, 0.7))
    doc.frame_current = 0
    for i in range(2) if frame > 10 else ():
        layer.keyframe_set("points[%d].pos" % i, 10, interp="CYCLE", cycle_back=10)
    assert [len(layer.keyframes("points[%d].pos" % i)) for i in range(2)] == [2, 3]
    doc.frame_current = frame
    wm.set_edit_mode("POSE")
    assert cut(layer) == DONE
    doc.frame_current = 0
    assert bool(keyed_on(layer, frame)) == keys, (cut.__name__, frame, keyed_on(layer, frame))

# --- Mirror X between two layers, each in a place and turn of its own: the image of what is pasted on the other keys nothing
for place, turn in (((0.37, 0.11), 17.0), ((-0.213, 0.059), -33.0), ((0.1, 0.7), 71.0)):
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.auto_key = True
    left = layers.active
    left.name = "Ear_L"
    left.add_curve([(0.21, 0.13), (0.43, 0.32), (0.71, 0.19)], fill=False)
    left.location_x, left.location_y = place
    left.rotation = turn
    assert ops.layer.symmetrize() == DONE
    right = layers["Ear_R"]
    layers.active = left
    assert ops.layer.mirror_x_set(on="1") == DONE
    for frame, angle in ((5, "25"), (10, "-20")):
        doc.frame_current = frame
        ops.mesh.select_all()
        assert ops.mesh.rotate(angle=angle) == DONE
    doc.frame_current = 0
    for layer in (left, right):
        for path in paths(layer):
            if 10 in [k["frame"] for k in layer.keyframes(path)]:
                layer.keyframe_set(path, 10, interp="CYCLE", cycle_back=10)
    doc.frame_current = 13
    wm.set_edit_mode("POSE")
    ops.mesh.select_all()
    ops.mesh.copy()
    assert ops.mesh.paste(keyframes="1") == DONE and (left.point_count, right.point_count) == (6, 6)
    doc.frame_current = 0
    assert not keyed_on(left, 13) and not keyed_on(right, 13), (place, keyed_on(left, 13), keyed_on(right, 13))

print("new points key nothing: ok")
