"""Cuts and paint made in Edit Frame 0 on a frame where the drawing is keyed turned or resized leave what the same ones made
on frame 0 do, on both frames: a bite, a hole, a fill cut across, a line cut, paint added, a sub shape applied and a line
trimmed at the line art. The new edge's handles turned from where they show there as if that were frame 0, and tore the
edge on frame 0 and on every other keyed frame. Made between two keys it leaves the keyed frames as they are, too.

Run with:  OpenAnimate --background --python tests/test_cut_edit_frame_zero.py
"""

import math

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
FIN = {'FINISHED'}
RED = (0.9, 0.3, 0.2, 1.0)
PIXEL = 2.0 / 1080


def line(ax, ay, bx, by, count=40):
    return [(ax + (bx - ax) * i / (count - 1), ay + (by - ay) * i / (count - 1)) for i in range(count)]


def segments(layer, frame, steps=16):
    doc.frame_current = frame
    points, out = [p[:2] for p in layer.points], []
    for c in range(layer.curve_count):
        on, sides = layer.curve_points(c), layer.curve_handles(c)
        for i in range(len(on) if layer.curve_closed(c) else len(on) - 1):
            j = (i + 1) % len(on)
            b = (points[on[i]], sides[i][2], sides[j][1], points[on[j]])
            out.append([tuple(b[0][k] * (1 - t) ** 3 + 3 * b[1][k] * t * (1 - t) ** 2 + 3 * b[2][k] * t * t * (1 - t) +
                              b[3][k] * t ** 3 for k in (0, 1)) for t in (q / steps for q in range(steps + 1))])
    return out


def off(place, outline):
    best = 9.0
    for run in outline:
        for (ax, ay), (bx, by) in zip(run, run[1:]):
            dx, dy = bx - ax, by - ay
            t = max(0.0, min(1.0, ((place[0] - ax) * dx + (place[1] - ay) * dy) / max(dx * dx + dy * dy, 1e-18)))
            best = min(best, math.hypot(place[0] - ax - t * dx, place[1] - ay - t * dy))
    return best


def same(a, b, what):
    for one, other in ((a, b), (b, a)):
        worst = max((off(p, other), p) for run in one for p in run)
        assert worst[0] < 4e-3, (*what, "off by", worst)


R = math.radians(35)
# What keys it, the same place on frame 0, and how much bigger things are there.
WAYS = {
    "turned a quarter": (lambda: ops.mesh.rotate(angle="90"), lambda x, y: (y, -x), 1),
    "turned": (lambda: ops.mesh.rotate(angle="35"),
               lambda x, y: (x * math.cos(R) + y * math.sin(R), -x * math.sin(R) + y * math.cos(R)), 1),
    "half as big": (lambda: ops.mesh.resize(scale_x=".5", scale_y=".5"), lambda x, y: (2 * x, 2 * y), 2),
}


def fresh(kind, do, sub=False):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.auto_key = True
    layer = layers.active
    layer.add_primitive(kind, [(-0.4, -0.3), (0.4, 0.3)], fill=True)
    if sub:
        parent = layer.shape_ids[0]
        layer.add_primitive("CIRCLE", [(-0.1, 0.1), (0.3, 0.5)], fill=True)
        (child,) = [s for s in layer.shape_ids if s != parent]
        assert ops.mesh.shape_parent_set(shape=str(child), parent=str(parent)) == FIN
        assert ops.mesh.shape_op_set(shape=str(child), op="SUBTRACT") == FIN
    else:
        layer.set_shape_style(0, fill=RED)
    doc.frame_current = 12
    ops.mesh.select_all()
    assert do() == FIN
    ops.mesh.select_none()
    return layer


def stroke(mode, points, size):
    ops.wm.tool_draw(mode=mode)
    wm.set_draw(fill_size=size, line_width=size, stabilize_window=0, fill_color=RED)
    rows = ";".join("%r,%r,1.0,%r" % (x, y, 0.008 * i) for i, (x, y) in enumerate(points))
    assert ops.draw.stroke(samples=rows, pixel=repr(PIXEL * size / 0.06)) == FIN
    ops.mesh.select_none()


# --- Strokes. ---------------------------------------------------------------------------------------------------------------
for kind in ("BOX", "CIRCLE"):
    for name, mode, points in (("a hole", "FILL_ERASER", line(0.0, 0.0, 0.04, 0.0, 6)),
                               ("a bite", "FILL_ERASER", line(0.0, 0.6, 0.0, 0.1)),
                               ("cut across", "FILL_ERASER", line(0.0, -1.0, 0.0, 1.0)),
                               ("a line cut", "STROKE_ERASER", line(-0.05, 0.1, 0.05, 0.6)),
                               ("paint", "FILL_PEN", line(0.0, 0.1, 0.0, 0.7))):
        for way, (do, to, big) in WAYS.items():
            shown = {}
            for there in (True, False):
                layer = fresh(kind, do)
                if there:
                    wm.set_edit_mode("EDIT_FRAME_0")
                    stroke(mode, points, 0.06)
                else:
                    doc.frame_current = 0
                    stroke(mode, [to(*p) for p in points], 0.06 * big)
                shown[there] = {f: segments(layer, f) for f in (12, 0)}
            for f in (12, 0):
                same(shown[True][f], shown[False][f], (kind, name, way, "on frame", f))

# --- A sub shape applied. ---------------------------------------------------------------------------------------------------
for way, (do, _, _) in WAYS.items():
    shown = {}
    for there in (True, False):
        layer = fresh("BOX", do, True)
        if there:
            wm.set_edit_mode("EDIT_FRAME_0")
        else:
            doc.frame_current = 0
        child = next(s for s in layer.shape_ids if layer.shape_ids.index(s) == 1)
        assert ops.mesh.shape_apply(shape=str(child)) == FIN
        assert layer.shape_count == 1
        shown[there] = {f: segments(layer, f) for f in (12, 0)}
    for f in (12, 0):
        same(shown[True][f], shown[False][f], ("applied", way, "on frame", f))

# --- A line trimmed at the line art. ----------------------------------------------------------------------------------------
for way in ("turned a quarter", "turned"):
    do, to, _ = WAYS[way]
    shown = {}
    for there in (True, False):
        assert ops.wm.read_homefile(confirmed="1") == FIN
        doc.frame_current = 0
        doc.auto_key = True
        walls = layers.active
        corners = [(-0.3, -0.25), (0.3, -0.25), (0.3, 0.25), (-0.3, 0.25)]
        walls.add_curve(corners if there else [to(*p) for p in corners], closed=True)
        walls.line_art = True
        assert ops.layer.new() == FIN
        layer = layers.active
        layer.add_curve([(-0.5, -0.1), (0.0, 0.3), (0.45, 0.2)])
        layer.set_shape_style(0, line_width=0.12)
        doc.frame_current = 12
        ops.mesh.select_all()
        assert do() == FIN
        if there:
            wm.set_edit_mode("EDIT_FRAME_0")
        else:
            mid = [sum(p[k] for p in layer.points) / 3 for k in (0, 1)]
            doc.frame_current = 0
            mid0 = [sum(p[k] for p in layer.points) / 3 for k in (0, 1)]
            # What the drawing is moved by, turned about its own middle: the walls go along.
            by = [mid0[k] - to(*mid)[k] for k in (0, 1)]
            for i, p in enumerate(corners):
                walls.set_point(i, [to(*p)[k] + by[k] for k in (0, 1)])
        ops.mesh.select_all()
        assert ops.mesh.trim_to_line_art() == FIN, (way, there)
        shown[there] = {f: segments(layer, f) for f in (12, 0)}
    for f in (12, 0):
        same(shown[True][f], shown[False][f], ("trimmed", way, "on frame", f))

# --- Between two keys: the keyed frames have what a cut there leaves of them, all of it on the outline or in it. ------------
layer = fresh("CIRCLE", WAYS["turned a quarter"][0])
rest = {f: segments(layer, f, 40) for f in (0, 12)}
doc.frame_current = 6
wm.set_edit_mode("EDIT_FRAME_0")
stroke("FILL_ERASER", line(0.0, 0.6, 0.0, 0.2), 0.06)
a, b = segments(layer, 0), segments(layer, 12)
same([[(-y, x) for x, y in run] for run in a], b, ("made between keys, turned a quarter",))
assert max(off(run[0], rest[0]) for run in a) > 0.02, "nothing was cut"
print("Cut in Edit Frame 0 tests passed", flush=True)
