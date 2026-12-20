"""No handle past an open end: an open curve's first point has no in handle and its last no out handle, as no segment
is there for them to shape. Every edit that cuts or opens a curve (Delete Edges, Delete Points, the erasers) leaves
none on the new ends, with their keys and picks; the handles of the segments left are untouched, and one undo puts
everything back. Files that kept such handles lose them on opening. Each section builds its own scene.

Run with:  OpenAnimate --background --python tests/test_line_open_end_handles.py
"""

import os
import tempfile

import oanim

ops = oanim.ops
wm = oanim.wm
FOLDER = tempfile.mkdtemp()


def fresh():
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new() == {"FINISHED"}
    return oanim.data.layers.active


def rebase(name="rebase"):
    """Save and open again: the Python edits before become the file, not part of the next operator's undo step."""
    path = os.path.join(FOLDER, name + ".oanim")
    assert ops.wm.save_mainfile(filepath=path) == {"FINISHED"}
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {"FINISHED"}
    return oanim.data.layers.active


def bend_all(layer, curve, by=0.12):
    """Every point of `curve` with stored, bent handles (aligned): its in handle turned a little off the line."""
    for i, (_, h_in, _) in enumerate(layer.curve_handles(curve)):
        layer.move_handle(curve, i, "IN", (h_in[0] + by, h_in[1] - by * 0.5))


def handles(layer):
    return [layer.curve_handles(c) for c in range(layer.curve_count)]


def point_of(layer, curve, i):
    return layer.points[layer.curve_points(curve)[i]][:2]


def near(a, b, eps=1e-5):
    return abs(a[0] - b[0]) < eps and abs(a[1] - b[1]) < eps


def no_open_end_handles(layer, what):
    assert layer.open_end_handles == 0, "%s: %d handles left past an open end" % (what, layer.open_end_handles)
    for c in range(layer.curve_count):
        if layer.curve_closed(c):
            continue
        h = layer.curve_handles(c)
        first, last = point_of(layer, c, 0), point_of(layer, c, len(h) - 1)
        assert near(h[0][1], first), "%s: curve %d's first point shows an in handle %s at %s" % (what, c, h[0][1], first)
        assert near(h[-1][2], last), "%s: curve %d's last point shows an out handle %s at %s" % (what, c, h[-1][2], last)


def kept_segments(layer):
    """{(a, b): (out handle of a, in handle of b)} for every segment, by point index."""
    out = {}
    for c in range(layer.curve_count):
        pts, h = layer.curve_points(c), layer.curve_handles(c)
        n = len(pts)
        for s in range(n if layer.curve_closed(c) else n - 1):
            a, b = s, (s + 1) % n
            out[(pts[a], pts[b])] = (h[a][2], h[b][1])
    return out


def segments_unchanged(before, after, what):
    for seg, hs in after.items():
        assert seg in before, "%s: a new segment %s" % (what, seg)
        b = before[seg]
        assert near(b[0], hs[0]) and near(b[1], hs[1]), "%s: segment %s bent: %s -> %s" % (what, seg, b, hs)


# --- Delete Edges on a closed loop: the new ends keep no handle into the edge that went --------------------------------
layer = fresh()
layer.add_curve([(0.0, 0.0), (0.4, 0.0), (0.4, 0.4), (0.0, 0.4)], closed=True)
bend_all(layer, 0)
layer = rebase("loop")
assert layer.open_end_handles == 0
before_handles, before_segments = handles(layer), kept_segments(layer)
ops.mesh.select_mode_edge()
ops.mesh.select_none()
layer.select_points([0, 1])
assert ops.mesh.delete_edges() == {"FINISHED"}
assert layer.curve_count == 1 and not layer.curve_closed(0)
no_open_end_handles(layer, "Delete Edges on a loop")
segments_unchanged(before_segments, kept_segments(layer), "Delete Edges on a loop")
ops.ed.undo()
assert layer.curve_closed(0) and handles(layer) == before_handles, "one undo puts the loop and its handles back"
ops.ed.redo()
no_open_end_handles(layer, "redo")

# --- The user's 3-way points: two loops joined by two lines, edges deleted beside the joins ---------------------------
layer = fresh()
layer.add_curve([(0.0, 0.0), (0.5, -0.3), (1.0, 0.0), (0.5, 0.3)], closed=True)  # points 0-3
layer.add_curve([(2.0, 0.0), (2.5, -0.3), (3.0, 0.0), (2.5, 0.3)], closed=True)  # points 4-7
layer.add_curve([(1.0, 0.0), (2.0, 0.0)])  # 8, 9: on 2 and 4
layer.add_curve([(0.5, 0.3), (2.5, 0.3)])  # 10, 11: on 3 and 7
ops.mesh.select_mode_point()
ops.mesh.select_all()
assert ops.mesh.merge_by_distance(distance=0.001) == {"FINISHED"}
assert layer.point_count == 8, layer.point_count
for c in range(layer.curve_count):
    bend_all(layer, c)
layer = rebase("three_way")
three = [p for p in range(layer.point_count)
         if sum(layer.curve_points(c).count(p) for c in range(layer.curve_count)) >= 2]
assert len(three) == 4, ("3-way points", three)
before_segments = kept_segments(layer)
ops.mesh.select_mode_edge()
# The loops' edges between each pair of joins: the shape becomes one outline through the joining lines.
ops.mesh.select_none()
a, b = [layer.points.index(next(q for q in layer.points if near(q[:2], xy))) for xy in ((1.0, 0.0), (0.5, 0.3))]
layer.select_points([a, b])
assert ops.mesh.delete_edges() == {"FINISHED"}
ops.mesh.select_none()
a, b = [layer.points.index(next(q for q in layer.points if near(q[:2], xy))) for xy in ((2.0, 0.0), (2.5, 0.3))]
layer.select_points([a, b])
assert ops.mesh.delete_edges() == {"FINISHED"}
no_open_end_handles(layer, "3-way points after Delete Edges")
segments_unchanged(before_segments, kept_segments(layer), "3-way points after Delete Edges")

# --- Delete Points on a line's last point: the new last point keeps no handle toward it ---------------------------------
layer = fresh()
layer.add_curve([(0.0, 0.0), (0.3, 0.1), (0.6, 0.0), (0.9, 0.1), (1.2, 0.0)])
bend_all(layer, 0)
layer = rebase("end")
before_segments = kept_segments(layer)
ops.mesh.select_mode_point()
ops.mesh.select_none()
layer.select_points([4])
assert ops.mesh.delete() == {"FINISHED"}
assert layer.curve_count == 1 and len(layer.curve_points(0)) == 4, layer.curve_points(0)
no_open_end_handles(layer, "Delete Points on the last point")
segments_unchanged(before_segments, kept_segments(layer), "Delete Points on the last point")

# --- X in Edges mode on a middle edge: both pieces' new ends ------------------------------------------------------------
layer = fresh()
layer.add_curve([(0.0, 0.0), (0.3, 0.1), (0.6, 0.0), (0.9, 0.1), (1.2, 0.0)])
bend_all(layer, 0)
layer = rebase("middle")
before_segments = kept_segments(layer)
ops.mesh.select_mode_edge()
ops.mesh.select_none()
layer.select_points([2, 3])
assert ops.mesh.delete() == {"FINISHED"}
assert layer.curve_count == 2, layer.curve_count
no_open_end_handles(layer, "X on a middle edge")
segments_unchanged(before_segments, kept_segments(layer), "X on a middle edge")

# --- Keys on a later frame and a picked handle go with it ---------------------------------------------------------------
layer = fresh()
layer.add_curve([(0.0, 0.0), (0.4, 0.0), (0.4, 0.4), (0.0, 0.4)], closed=True)
bend_all(layer, 0)
layer = rebase("keys")
oanim.data.document.auto_key = True
oanim.data.document.frame_current = 10
h = layer.curve_handles(0)
assert ops.anim.keyframe_insert() in ({"FINISHED"}, {"CANCELLED"})
layer.move_handle(0, 1, "IN", (h[1][1][0] - 0.1, h[1][1][1] + 0.2))  # point 1's handles, keyed on frame 10
layer.move_handle(0, 0, "OUT", (h[0][2][0] + 0.1, h[0][2][1] + 0.2))
layer = rebase("keys2")
oanim.data.document.frame_current = 10
oanim.data.document.frame_current = 0
ops.mesh.select_mode_edge()
ops.mesh.select_none()
layer.select_handle(0, 0, "OUT")
layer.select_points([0, 1])
assert ops.mesh.delete_edges() == {"FINISHED"}
no_open_end_handles(layer, "keys on frame 10, frame 0")
oanim.data.document.frame_current = 10
no_open_end_handles(layer, "keys on frame 10, frame 10")
oanim.data.document.frame_current = 0

# --- The Stroke Eraser cutting through a bent line ------------------------------------------------------------------------
layer = fresh()
layer.add_curve([(-0.8 + 0.2 * i, 0.0) for i in range(9)])
layer.set_shape_style(0, line_width=0.05, line=(0.0, 0.0, 0.0, 1.0))
bend_all(layer, 0, by=0.03)
layer = rebase("eraser")
ops.draw.preset_load(name="Stroke Eraser")
ops.draw.preset_reset(name="Stroke Eraser")
wm.set_draw(fill_size=0.06, use_pressure=False, stabilization=0.0)
pixel = 2.0 / oanim.data.document.height
rows = ";".join("%r,%r,1.0,%r" % (0.1, -0.3 + 0.6 * i / 39, 0.008 * i) for i in range(40))
assert ops.draw.stroke(samples=rows, pixel=pixel) == {"FINISHED"}
assert layer.curve_count >= 2, ("the line cut in two", layer.curve_count)
no_open_end_handles(layer, "Stroke Eraser")

# --- A file that kept handles past an open end loses them on opening -----------------------------------------------------
layer = fresh()
layer.add_curve([(0.0, 0.0), (0.4, 0.2), (0.8, 0.0)])
bend_all(layer, 0)
layer.move_handle(0, 2, "OUT", (1.0, 0.3))  # a Python edit: no operator runs after it
layer.move_handle(0, 0, "IN", (-0.2, 0.3))
assert layer.open_end_handles == 2, layer.open_end_handles
path = os.path.join(FOLDER, "old.oanim")
assert ops.wm.save_mainfile(filepath=path) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {"FINISHED"}
no_open_end_handles(oanim.data.layers.active, "opened")

# Given on the command line it opens with no operator round it (whose clean-up after it would hide a load that kept them).
import subprocess
import sys
check = ("import oanim; n = sum(l.open_end_handles for l in oanim.data.layers.all() if l.type == 'VECTOR'); "
         "assert n == 0, ('opened from the command line', n)")
p = subprocess.run([sys.executable, "--background", path, "--python-expr", check], capture_output=True, timeout=120)
assert p.returncode == 0, (p.returncode, p.stdout[-2000:], p.stderr[-2000:])

print("test_line_open_end_handles: ok")
