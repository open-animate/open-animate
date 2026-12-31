"""New points on a line whose last keys are Cycle: each takes the pose those keys hold, for the stretch that arrives at them,
not the loop's first pose, which is what shows on their own frame. So up to that frame an edit gives the same drawing as with
the last keys Smooth: Subdivide, a point added, the erasers, the Fill Pen, a sub shape applied, Align and the Fill
Bucket, and an action mirrored onto a point with no partner.

Run with:  OpenAnimate --background --python tests/test_cycle_new_points.py
"""

import math

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
DONE = {'FINISHED'}
FIRST, LAST = 5, 10


def keyed(layer):
    paths = ["points[%d].%s" % (i, what) for i in range(layer.point_count) for what in ("pos", "radius")]
    for c in range(layer.curve_count):
        paths += ["curves[%d].points[%d].%s" % (c, i, what) for i in range(len(layer.curve_points(c)))
                  for what in ("handle_in", "handle_out")]
    return [p for p in paths if layer.keyframes(p)]


def scene(cycle, bulge=False):
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.auto_key = True
    layer = layers.active
    layer.name = "Lines"
    layer.add_curve([(-0.6, 0.0), (-0.2, 0.2), (0.2, 0.1), (0.6, -0.1)], fill=False)
    layer.add_curve([(-0.5, -0.9), (0.1, -0.9), (0.1, -0.5), (-0.2, -0.45), (-0.5, -0.5)], closed=True, fill=True)
    layer.add_curve([(-0.1, -0.8), (0.5, -0.8), (0.5, -0.6), (-0.1, -0.6)], closed=True, fill=True)
    layer.add_curve([(0.3, 0.4), (0.9, 0.4), (0.9, 0.8), (0.3, 0.8)], closed=True, fill=False)
    for frame, angle in ((FIRST, 30), (LAST, -25)):
        doc.frame_current = frame
        ops.mesh.select_all()
        assert ops.mesh.rotate(angle=str(angle)) == DONE
        assert ops.mesh.translate(move_x=".1") == DONE
        ops.mesh.select_none()
        layer.select_points(list(range(0, layer.point_count, 2)))
        assert ops.mesh.radius_scale(factor=str(1 + 0.05 * frame)) == DONE
    if bulge:  # (the filled shape's lowest side, on the last pose alone)
        ops.mesh.select_none()
        at = layer.shown()[0]
        a, b = (at[layer.curve_points(1)[i]] for i in (0, 1))
        way = (b[0] - a[0], b[1] - a[1])
        for i, side, t in ((0, "OUT", 0.3), (1, "IN", 0.7)):
            layer.place_handle(1, i, side, (a[0] + way[0] * t + way[1] * 0.6, a[1] + way[1] * t - way[0] * 0.6))
    doc.frame_current = 0  # (records the last edits)
    paths = [p for p in keyed(layer) if LAST in [k["frame"] for k in layer.keyframes(p)]]
    assert len(paths) > 20, paths
    for path in paths if cycle else ():
        layer.keyframe_set(path, LAST, interp="CYCLE", cycle_back=LAST - FIRST)
    # The pens as they are after a first stroke, whichever was made before.
    ops.wm.tool_draw(mode="STROKE_ERASER")
    wm.set_draw(line_width=0.02, fill_size=0.12, stabilize_window=0, fill_color=(0.9, 0.7, 0.5, 1.0))
    stroke((3.0, 3.0), (3.1, 3.1))
    return layers["Lines"]


def stroke(a, b):
    rows = ["%r,%r,1.0,%r" % (a[0] + (b[0] - a[0]) * i / 40, a[1] + (b[1] - a[1]) * i / 40, 0.008 * i) for i in range(41)]
    return ops.draw.stroke(samples=";".join(rows), pixel=repr(2 / 1080))


def shown(layer):
    """The drawing on every frame up to the last keys': each curve's points, widths and handles."""
    out = []
    for frame in range(LAST):
        doc.frame_current = frame
        points, curves = layer.shown()[:2]
        out.append([[(*points[p[0]][:3], *p[1], *p[2]) for p in curve[0]] for curve in curves])
    doc.frame_current = 0
    return out



def widths(layer):
    """What every point's width is keyed at."""
    return [k["value"] for i in range(layer.point_count) for k in layer.keyframes("points[%d].radius" % i)]


def subdivide(layer):
    ops.mesh.select_all()
    return ops.mesh.subdivide(number_cuts="2")


def drawn_with(mode, a, b):
    def run(layer):
        ops.wm.tool_draw(mode=mode)
        return stroke(a, b)
    return run


def sub_shape(layer):
    under, over = layer.shapes[1][0], layer.shapes[2][0]
    assert ops.mesh.shape_parent_set(shape=over, parent=under) == DONE
    return ops.mesh.shape_apply(shape=over)


def align(layer):
    ops.mesh.select_all()
    return ops.mesh.handles_align()


def bucket(layer):
    return ops.draw.fill_bucket(x=str(int(0.6 * doc.height / 2 + doc.width / 2)), y=str(int(0.4 * doc.height / 2)),
                                sample="ACTIVE", close_gaps="0")


for name, edit in (("Subdivide", subdivide), ("a point added", lambda layer: layer.split_segment(0, 1, 0.4)),
                   ("the Stroke Eraser", drawn_with("STROKE_ERASER", (-0.42, -0.1), (-0.38, 0.4))),
                   ("the Fill Eraser", drawn_with("FILL_ERASER", (-0.3, -1.0), (-0.3, -0.4))),
                   ("the Fill Pen", drawn_with("FILL_PEN", (-0.5, -0.7), (-0.8, -0.7))),
                   ("the Fill Eraser beside a side that bulges", drawn_with("FILL_ERASER", (-0.3, -0.8), (-0.1, -0.8))),
                   ("a sub shape applied", sub_shape), ("Align", align), ("the Fill Bucket", bucket)):
    seen = []
    for cycle in (False, True):
        layer = scene(cycle, bulge="bulges" in name)
        before = shown(layer)
        done = edit(layer)
        assert done == DONE or isinstance(done, int), (name, done)
        seen.append((before, shown(layer), layer.point_count, widths(layer)))
    (was, smooth, count, wide), (was_too, cycled, count_too, wide_too) = seen
    assert was == was_too and smooth != was and count == count_too, (name, "the same to start with, and changed", count)
    off = max(abs(a - b) for a, b in zip(wide, wide_too))
    assert len(wide) == len(wide_too) and off < 1e-4, (name, "a width off", off)
    for frame, (a, b) in enumerate(zip(smooth, cycled)):
        assert [len(c) for c in a] == [len(c) for c in b], (name, frame)
        off = max(abs(u - v) for c, d in zip(a, b) for p, q in zip(c, d) for u, v in zip(p, q))
        assert off < 1e-4, (name, "pulled out of shape on the way to the Cycle's key", frame, off)

# --- An action mirrored: a point with no partner, on a line whose image has none, stays on that line ---------------------------
seen = []
for cycle in (False, True):
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.auto_key = True
    assert ops.layer.new_bone() == DONE
    rig = layers.active
    rig.name = "Rig"
    ops.armature.bone_add(name="Turn_L", head_x="0.5", head_y="1.5", tail_x="1.0", tail_y="1.5")
    rig.bone_set("Turn_L", strength=0.0)
    assert ops.layer.new() == DONE
    layers.active.name = "Face_X"
    layers["Face_X"].add_curve([(0.5, -0.5), (0.5, 0.5), (0.0, 0.8), (-0.5, 0.5), (-0.5, -0.5), (0.0, -0.8)], closed=True)
    ops.layer.move_to_group(group=str(rig.id))
    face = layers["Face_X"]
    extra = face.split_segment(0, 1, 0.5)
    layers.active = rig = layers["Rig"]
    rig.select_bone("Turn_L")
    turned = rig.bones[0]["setup_angle"] + 1.2
    assert ops.anim.action_new(name="Turn_L", action_bone="1") == DONE
    doc.frame_current = LAST
    rig.bone_set("Turn_L", angle=turned)
    face.set_point(3, (-0.2, 0.6))
    face.set_point(4, (-0.7, 0.3))
    doc.frame_current = 0
    paths = [p for p in keyed(face) if LAST in [k["frame"] for k in face.keyframes(p)]]
    assert paths
    for path in paths if cycle else ():
        face.keyframe_set(path, LAST, interp="CYCLE", cycle_back=FIRST)
    doc.action = ""
    layers.active = rig
    ops.armature.select_none()
    rig.select_bone("Turn_L")
    assert ops.armature.symmetrize(action_bone_actions="1") == DONE
    layers.active = layers["Rig"]
    doc.action = "Turn_R"
    seen.append(shown(layers["Face_X"]))
assert seen[0][0] != seen[0][-1], "the mirrored action moves the face"
off = max(abs(u - v) for a, b in zip(*seen) for c, d in zip(a, b) for p, q in zip(c, d) for u, v in zip(p, q))
assert off < 1e-4, ("off the mirrored line on the way to the Cycle's key", off)

print("cycle new points: ok")
