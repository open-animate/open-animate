"""What a cut, paint or an applied sub shape leaves of a fill's outline keeps how its points are: Align on their handles, and
their curvature. A point beside a cut, its handle only shorter, keeps Align too; where the cut goes through, and at the
corners it makes, the handles are free. Every point of the outline came back with free handles and the usual curvature,
those nowhere near the cut as well, so dragging one handle of a circle bitten elsewhere broke it there.

Run with:  OpenAnimate --background --python tests/test_cut_keeps_align.py
"""

import math
import os
import tempfile

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
FIN = {'FINISHED'}
RED = (0.9, 0.3, 0.2, 1.0)


def line(ax, ay, bx, by, count=40):
    return [(ax + (bx - ax) * i / (count - 1), ay + (by - ay) * i / (count - 1)) for i in range(count)]


def stroke(mode, points, size=0.06):
    ops.wm.tool_draw(mode=mode)
    wm.set_draw(fill_size=size, stabilize_window=0, fill_color=RED)
    rows = ";".join("%r,%r,1.0,%r" % (x, y, 0.008 * i) for i, (x, y) in enumerate(points))
    assert ops.draw.stroke(samples=rows, pixel=repr(2.0 / 1080)) == FIN
    ops.mesh.select_none()


def kinds(layer):
    """{point id: (its handles' alignment, its curvature)} and {point id: its two handles, from it}."""
    kind, handles = {}, {}
    ids, points = layer.point_ids, [p[:2] for p in layer.points]
    for c in range(layer.curve_count):
        for p, (align, *ends), curvature in zip(layer.curve_points(c), layer.curve_handles(c), layer.curve_curvatures(c)):
            kind[ids[p]] = (align, round(curvature, 5))
            handles[ids[p]] = [(x - points[p][0], y - points[p][1]) for x, y in ends]
    return kind, handles


def in_line(handles):
    (ax, ay), (bx, by) = handles
    return ax * bx + ay * by < -0.9999 * math.hypot(ax, ay) * math.hypot(bx, by) < 0.0


def fresh(kind="CIRCLE", keyed=False):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.auto_key = True
    layer = layers.active
    layer.add_primitive(kind, [(-0.4, -0.3), (0.4, 0.3)], fill=True)
    layer.set_shape_style(0, fill=RED)
    ops.mesh.select_none()
    if keyed:
        doc.frame_current = 12
        ops.mesh.select_all()
        assert ops.mesh.rotate(angle="90") == FIN
        ops.mesh.select_none()
        doc.frame_current = 0
    return layer


def check(layer, was, name, least):
    """At least `least` points of the outline are still there, each as it was; and what is aligned lies in line."""
    kind, handles = kinds(layer)
    kept = [i for i in kind if i in was]
    frame = doc.frame_current
    doc.frame_current = 12
    there = kinds(layer)
    for i, (align, _) in there[0].items():
        end = min(math.hypot(*h) for h in there[1][i]) < 1e-6
        assert align == "FREE" or end or in_line(there[1][i]), (name, i, "out of line on frame 12", there[1][i])
    doc.frame_current = frame
    assert len(kept) >= least, (name, "points kept", len(kept))
    for i in kept:
        assert kind[i] == was[i], (name, i, "is", kind[i], "was", was[i])
    for i, (align, _) in kind.items():
        # (A line's end has one handle, in line with nothing.)
        end = min(math.hypot(*h) for h in handles[i]) < 1e-6
        assert align == "FREE" or end or in_line(handles[i]), (name, i, "aligned, out of line", handles[i])


# --- Cuts and paint that go between the points: each still there is as it was, the one beside the cut too. ------------------
for keyed in (False, True):
    for kind, plain in (("CIRCLE", "ALIGNED"), ("BOX", "FREE")):
        for name, mode, points, least in (
                ("a bite", "FILL_ERASER", line(0.6, 0.5, 0.24, 0.18), 4 if kind == "CIRCLE" else 3),
                ("a hole", "FILL_ERASER", line(-0.05, 0.0, 0.05, 0.0), 4),
                ("cut in two", "FILL_ERASER", line(0.15, -0.5, 0.15, 0.5), 4),
                ("paint added", "FILL_PEN", line(0.2, 0.2, 0.5, 0.45), 3)):
            layer = fresh(kind, keyed)
            was, _ = kinds(layer)
            assert {a for a, _ in was.values()} == {plain}, was
            # (A circle's own is not a new point's.)
            assert all(c != 0.3 for _, c in was.values()), was
            stroke(mode, points)
            assert set(layer.point_ids) - set(was), (kind, name, "changed nothing")
            what = (kind, name, "keyed" if keyed else "not keyed")
            check(layer, was, what, least)
            now, _ = kinds(layer)
            assert ops.ed.undo() == FIN and kinds(layers.active)[0] == was, (what, "undone")
            assert ops.ed.redo() == FIN and kinds(layers.active)[0] == now, (what, "done again")

# Its corners are free: where the bite's sides meet the circle, nothing is aligned.
layer = fresh()
was, _ = kinds(layer)
stroke("FILL_ERASER", line(0.6, 0.5, 0.24, 0.18))
kind, handles = kinds(layer)
corners = [i for i in kind if not in_line(handles[i])]
assert len(corners) >= 2 and all(kind[i][0] == "FREE" for i in corners), (corners, kind)

# So a handle dragged turns the other still.
assert ops.wm.read_homefile(confirmed="1") == FIN
layer = fresh()
was, _ = kinds(layer)
stroke("FILL_ERASER", line(0.6, 0.5, 0.24, 0.18))
curve, at = next((c, i) for c in range(layer.curve_count) for i, p in enumerate(layer.curve_points(c))
                 if layer.point_ids[p] in was and layer.points[p][0] < -0.3)
x, y = layer.points[layer.curve_points(curve)[at]][:2]
layer.move_handle(curve, at, "OUT", (x + 0.1, y + 0.2))
assert in_line(kinds(layer)[1][layer.point_ids[layer.curve_points(curve)[at]]]), "one handle turned, the other left"

# --- Handles made free by hand stay free: Align is what it was, not worked out from how they lie. ----------------------------
layer = fresh()
ops.mesh.select_all()
assert ops.mesh.handles_unalign() == FIN
ops.mesh.select_none()
was, _ = kinds(layer)
assert {a for a, _ in was.values()} == {"FREE"}
stroke("FILL_ERASER", line(0.6, 0.5, 0.24, 0.18))
check(layer, was, "free by hand", 4)

# --- A sub shape applied, with and without smoothing: both outlines' points are as they were. --------------------------------
for smoothing in ("0", "0.05"):
    layer = fresh()
    layer.add_primitive("CIRCLE", [(0.2, -0.1), (0.7, 0.35)], fill=True)
    ops.mesh.select_none()
    was, _ = kinds(layer)
    parent, child = layer.shape_ids[0], layer.shape_ids[1]
    assert ops.mesh.shape_parent_set(shape=str(child), parent=str(parent)) == FIN
    if smoothing != "0":
        assert ops.mesh.shape_smoothing_set(shape=str(child), value=smoothing) == FIN
    assert ops.mesh.shape_apply(shape=str(child)) == FIN
    assert layer.shape_count == 1, layer.shape_count
    check(layer, was, ("applied, smoothing", smoothing), 4)

# --- Mirror X: the other side's too. ----------------------------------------------------------------------------------------
layer = fresh()
assert ops.layer.mirror_x_set(on="1") == FIN
was, _ = kinds(layer)
stroke("FILL_ERASER", line(0.6, 0.5, 0.24, 0.18))
check(layer, was, "mirrored", 4)

# --- The fill bent out of shape on another frame, where the cut goes: what the cut puts in isn't Align, out of line there. ----
for points in (line(0.55, 0.45, 0.2, 0.12), line(-0.05, 0.05, 0.08, 0.02), line(0.55, 0.0, 0.1, 0.05)):
    layer = fresh()
    doc.frame_current = 12
    for i, (dx, dy) in enumerate(((0.5, 0.1), (-0.1, 0.6), (0.3, -0.4), (-0.2, 0.2))):
        x, y = layer.points[i][:2]
        layer.set_point(i, (x + dx, y + dy))
    doc.frame_current = 0
    was, _ = kinds(layer)
    stroke("FILL_ERASER", points)
    assert set(layer.point_ids) - set(was)
    check(layer, was, ("bent on frame 12", points[0]), 1)

# --- What an eraser or the Fill Pen puts in is Align where it is smooth, and so one handle dragged turns the other. ----------
for mode in ("FILL_ERASER", "FILL_PEN"):
    for keyed in (False, True):
        layer = fresh(keyed=keyed)
        was, _ = kinds(layer)
        stroke(mode, line(0.62, 0.1, 0.3, 0.02), 0.16)
        kind, handles = kinds(layer)
        added = [i for i in kind if i not in was]
        smooth = [i for i in added if in_line(handles[i])]
        assert smooth, (mode, keyed, "no smooth point put in", handles)
        assert all(kind[i][0] == "ALIGNED" for i in smooth), (mode, keyed, "smooth but free", [kind[i] for i in smooth])
        assert all(kind[i][0] == "FREE" for i in added if i not in smooth), (mode, keyed, "a corner held in line")
        if keyed:
            # (Turned as a whole on frame 12, they are in line there too.)
            doc.frame_current = 12
            handles = kinds(layer)[1]
            assert all(in_line(handles[i]) for i in smooth), (mode, "out of line on frame 12")
            doc.frame_current = 0

# --- In Edit Frame 0 on another frame, and in a frame-by-frame drawing. ------------------------------------------------------
layer = fresh(keyed=True)
was, _ = kinds(layer)
doc.frame_current = 12
wm.set_edit_mode("EDIT_FRAME_0")
stroke("FILL_ERASER", line(0.5, 0.6, 0.18, 0.24))
assert set(layer.point_ids) - set(was)
doc.frame_current = 0
check(layer, was, "Edit Frame 0", 4)

assert ops.wm.read_homefile(confirmed="1") == FIN
assert ops.layer.new_fbf_vector() == FIN
layer = layers.active
layer.add_primitive("CIRCLE", [(-0.4, -0.3), (0.4, 0.3)], fill=True)
layer.set_shape_style(0, fill=RED)
ops.mesh.select_none()
doc.frame_current = 6
assert ops.fbf.drawing_new(mode="DUPLICATE") == FIN
was, _ = kinds(layer)
assert len(was) == 4 and {a for a, _ in was.values()} == {"ALIGNED"}
stroke("FILL_ERASER", line(0.6, 0.5, 0.24, 0.18))
assert set(layer.point_ids) - set(was)
check(layer, was, "a frame-by-frame drawing", 4)
doc.frame_current = 1
assert len(kinds(layer)[0]) == 4, "the drawing before is as it was"

# --- Lines cut by the Stroke Eraser and the trimmer keep theirs as well. -----------------------------------------------------
for mode in ("STROKE_ERASER", "TRIMMER"):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    layer = layers.active
    layer.add_primitive("CIRCLE", [(-0.4, -0.3), (0.4, 0.3)], fill=False)
    layer.add_curve([(0.1, 0.0), (0.1, 0.5)])
    layer.add_curve([(0.25, 0.0), (0.25, 0.5)])
    ops.mesh.select_none()
    was, _ = kinds(layer)
    stroke(mode, line(0.18, 0.2, 0.18, 0.4))
    assert set(layer.point_ids) - set(was), mode
    check(layer, was, mode, 4)

# --- Saved and opened. ------------------------------------------------------------------------------------------------------
layer = fresh()
stroke("FILL_ERASER", line(0.6, 0.5, 0.24, 0.18))
was, _ = kinds(layer)
path = os.path.join(tempfile.mkdtemp(prefix="oanim_align_"), "a.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == FIN and ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN
assert kinds(next(l for l in layers.all() if l.point_count))[0] == was

print("Cut keeps align tests passed", flush=True)
