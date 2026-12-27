"""A line cut by points put into it on a posed frame looks as it did on every frame: its ends' handles shorten on all of them,
their keys with them, not on the frame shown alone. Taken out again there (Dissolve, a gradient's -), it is the line it was.

Run with:  OpenAnimate --background --python tests/test_cut_on_every_frame.py
"""

import math

import oanim

doc, layers, ops = oanim.data.document, oanim.data.layers, oanim.ops
FIN = {'FINISHED'}


def arch(keyed):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    ops.layer.new()
    layer = layers.active
    layer.add_curve([(-0.5, 0.0), (0.5, 0.1)])
    layer.place_handle(0, 0, "OUT", (-0.4, 0.6))
    layer.place_handle(0, 1, "IN", (0.3, 0.7))
    if keyed:
        # Its handles on frame 20: one longer and turned, the other shorter.
        doc.frame_current = 20
        layer.place_handle(0, 0, "OUT", (-0.2, 0.9))
        layer.place_handle(0, 1, "IN", (0.4, 0.4))
    doc.frame_current = 0
    return layer


def handles(layer):
    """The two ends' facing handles on some frames, as offsets from their points."""
    out = {}
    for frame in (0, 10, 20):
        doc.frame_current = frame
        points, places = layer.points, layer.evaluated_handles(0)
        out[frame] = [tuple(places[i][k][a] - points[p][a] for a in (0, 1))
                      for i, k, p in ((0, 2, 0), (len(places) - 1, 1, 1))]
    return out


def shares(before, after):
    """What is left of each handle on each frame; it still points the same way."""
    left = []
    for frame in before:
        row = []
        for (bx, by), (ax, ay) in zip(before[frame], after[frame]):
            assert abs(bx * ay - by * ax) < 1e-5 and bx * ax + by * ay > 0.0, (frame, "turned", (bx, by), (ax, ay))
            row.append(math.hypot(ax, ay) / math.hypot(bx, by))
        left.append(row)
    return left


def check(layer, before, name):
    left = shares(before, handles(layer))
    assert left[0][0] < 0.95 and left[0][1] < 0.95, (name, "cut", left)
    for row in left[1:]:
        assert all(abs(a - b) < 1e-4 for a, b in zip(row, left[0])), (name, "each frame's handles cut alike", left)


for keyed in (False, True):
    for frame in (0, 10, 20):
        layer = arch(keyed)
        before = handles(layer)
        doc.frame_current = frame
        ops.mesh.select_all()
        assert ops.mesh.subdivide(number_cuts="1") == FIN
        check(layer, before, ("subdivide", keyed, frame))
# --- A point taken out on a posed frame: the handles left grow back on every frame.
def same(before, after, name):
    for frame in before:
        for b, a in zip(before[frame], after[frame]):
            assert math.dist(a, b) < 2e-3, (name, frame, "the handles before the cut", b, "and once taken out", a)


for keyed in (False, True):
    for frame in (0, 10, 20):
        layer = arch(keyed)
        before = handles(layer)
        doc.frame_current = 0
        ops.mesh.select_all()
        assert ops.mesh.subdivide(number_cuts="1") == FIN
        cut = handles(layer)
        doc.frame_current = frame
        ops.mesh.select_none()
        layer.select_points([2])
        assert ops.mesh.dissolve_points() == FIN
        after = handles(layer)
        if not keyed or frame == 0:
            same(before if not keyed else {0: before[0]}, after, ("dissolve", keyed, frame))
        # With handles keyed too, each frame's grows by as much.
        grown = [[math.hypot(*a) / math.hypot(*b) for b, a in zip(cut[f], after[f])] for f in cut]
        for row in grown:
            assert all(abs(x - y) < 1e-3 for x, y in zip(row, grown[0])), ("dissolve", keyed, frame, "grown alike", grown)

for frame in (0, 10):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    assert ops.layer.new_gradient(x1="-1", y1="0", x2="1", y2="0", color1="#000000", color2="#ffffff") == FIN
    layer = layers.active
    layer.place_handle(0, 0, "OUT", (-0.6, 0.8))
    layer.place_handle(0, 1, "IN", (0.6, 0.8))
    ops.gradient.span_set(span="0", falloff="LINEAR")
    before = handles(layer)
    doc.frame_current = 0
    assert ops.gradient.stop_add() == FIN
    doc.frame_current = frame
    assert ops.gradient.stop_remove(stop="1") == FIN
    same(before, handles(layer), ("gradient stop", frame))

# --- A cut between two poses that ease puts no key on the frame it is made on, whatever the last digits come to.
for whole in (True, False):
    for frame in range(2, 19):
        assert ops.wm.read_homefile(confirmed="1") == FIN
        doc.auto_key = True
        ops.layer.new()
        layer = layers.active
        layer.key_whole_drawing = whole
        layer.add_curve([(-0.5, 0.0), (0.5, 0.1), (1.0, -0.2)])
        ops.mesh.select_all()
        doc.frame_current = 20
        ops.mesh.translate(move_x="1", move_y=".6")
        doc.frame_current = 0
        for i in range(3):
            for f in (0, 20):
                layer.keyframe_set("points[%d].pos" % i, f, interp="EASE_IN_OUT")
        doc.frame_current = frame
        assert ops.mesh.subdivide(number_cuts="1") == FIN
        doc.frame_current = 0
        for i in range(len(layer.points)):
            keys = [k["frame"] for k in layer.keyframes("points[%d].pos" % i)]
            assert keys == [0, 20], ("a cut keyed the frame it was made on", whole, frame, i, keys)


# --- Cut while its points are moved with no key made (Auto Keying off): the point put in is moved on that frame alone, as they are.
def unkeyed(widths):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    ops.layer.new()
    layer = layers.active
    layer.add_curve([(-0.5, 0.0), (0.5, 0.0)])
    ops.mesh.select_all()
    doc.auto_key = True
    doc.frame_current = 20
    ops.mesh.translate(move_x=".4", move_y="0")
    if widths:
        assert ops.mesh.points_mean_set(what="WIDTH", value="1.5") == FIN
    doc.frame_current = 10
    doc.auto_key = False
    if widths:
        assert ops.mesh.points_mean_set(what="WIDTH", value="3") == FIN
    else:
        assert ops.mesh.translate(move_x="0", move_y=".5") == FIN
    assert ops.mesh.subdivide(number_cuts="1") == FIN
    seen = []
    for frame in (10, 0, 20, 10):
        doc.frame_current = frame
        seen.append([layer.radii[i] if widths else layer.points[i][1] for i in range(3)])
    return seen


for widths in (False, True):
    put, *others = unkeyed(widths)
    assert abs(put[2] - 0.5 * (put[0] + put[1])) < 1e-3 and put[2] > others[0][2] + 0.4, ("there it is moved with them", widths, put)
    for heights in others:
        assert abs(heights[2] - 0.5 * (heights[0] + heights[1])) < 1e-3, ("the point put in stayed moved", widths, others)
print("Cut on every frame tests passed")
