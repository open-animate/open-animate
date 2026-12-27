"""A corner an eraser or the Fill Pen leaves on a fill's outline stays on it on another keyed frame where handles bend it,
also where one of the stroke's own points all but touches that corner: the point stayed where it was as the corner went on
with the outline, or the corner's short handles were drawn out as far as it went, a spike or a loop in the fill there.

Run with:  OpenAnimate --background --python tests/test_cut_corner_knot.py
"""

import math

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
FIN = {'FINISHED'}
RED = (0.9, 0.3, 0.2, 1.0)


def segments(layer, frame, steps):
    """Each segment on `frame`, as places along it."""
    doc.frame_current = frame
    points, out = [p[:2] for p in layer.points], []
    for c in range(layer.curve_count):
        on, sides = layer.curve_points(c), layer.curve_handles(c)
        for i in range(len(on)):
            j = (i + 1) % len(on)
            b = (points[on[i]], sides[i][2], sides[j][1], points[on[j]])
            out.append([tuple(b[0][k] * (1 - t) ** 3 + 3 * b[1][k] * t * (1 - t) ** 2 + 3 * b[2][k] * t * t * (1 - t) +
                              b[3][k] * t ** 3 for k in (0, 1)) for t in (q / steps for q in range(steps + 1))])
    doc.frame_current = 0
    return out


def off(place, outline):
    best = 9.0
    for run in outline:
        for (ax, ay), (bx, by) in zip(run, run[1:]):
            dx, dy = bx - ax, by - ay
            t = max(0.0, min(1.0, ((place[0] - ax) * dx + (place[1] - ay) * dy) / max(dx * dx + dy * dy, 1e-18)))
            best = min(best, math.hypot(place[0] - ax - t * dx, place[1] - ay - t * dy))
    return best


def wander(k):
    """A stroke that turns a little each step, from beside the left side in over it."""
    x, y, way, out = -0.46, -0.12 + 0.0023 * k, 0.2, []
    for i in range(30):
        out.append((x, y))
        way += 0.16 * math.sin(i * 0.7 + k * 0.9)
        x, y = x + 0.015 * math.cos(way), y + 0.015 * math.sin(way)
    return out


STROKES = [("FILL_ERASER", 0.06, k) for k in (1, 8, 19)] + [("FILL_ERASER", 0.12, k) for k in (2, 29, 46, 53, 87)] + [
    ("FILL_PEN", 0.12, k) for k in (2, 82, 89, 96, 103)]
near = 0
for mode, size, k in STROKES:
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.auto_key = True
    layer = layers.active
    layer.add_primitive("BOX", [(-0.4, -0.3), (0.4, 0.3)], fill=True)
    layer.set_shape_style(0, fill=RED)
    ops.mesh.select_none()
    rest = segments(layer, 0, 60)
    # The left side bulges in on frame 12, its corners where they were.
    doc.frame_current = 12
    for i, p in enumerate(layer.curve_points(0)):
        x, y = layer.points[p][:2]
        for side, (hx, hy) in zip(("IN", "OUT"), layer.curve_handles(0)[i][1:]):
            if x < 0 and abs(hx - x) < 1e-6 and abs(hy - y) > 1e-3:
                layer.place_handle(0, i, side, (x + 0.25, hy), True)
    ops.mesh.select_none()
    bent = segments(layer, 12, 60)
    ops.wm.tool_draw(mode=mode)
    wm.set_draw(fill_size=size, stabilize_window=0, fill_color=RED)
    rows = ";".join("%r,%r,1.0,%r" % (x, y, 0.008 * i) for i, (x, y) in enumerate(wander(k)))
    assert ops.draw.stroke(samples=rows, pixel=repr(2.0 / 1080)) == FIN
    ops.mesh.select_none()
    here = segments(layer, 0, 8)
    there = segments(layer, 12, 8)
    for was, now in zip(here, there):
        if off(was[0], rest) < 3e-4:
            assert off(now[0], bent) < 5e-3, (mode, size, k, was[0], "on the outline, is off it at", now[0])
        if max(math.dist(was[0], q) for q in was) < 1e-3:
            near += 1
            assert max(math.dist(now[0], q) for q in now) < 5e-3, (mode, size, k, was[0], "a short edge drawn out")
# (Else nothing here is what it is about.)
assert near >= 4, near
print("Cut corner knot tests passed", flush=True)
