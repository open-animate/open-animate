"""The Fill Pen, the Fill Eraser and the Stroke Eraser in Edit Frame 0, on a frame where a deform bends the drawing: what is
left of an edge they cut stays where it showed, all along it, and where it was at rest. Its new end was put where the stroke
met the line and its handles made to show as they did there, which a bend between the two ends draws as another line.

Run with:  OpenAnimate --background --python tests/test_paint_edit_frame_zero_curve.py
"""

import math

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
FIN = {'FINISHED'}
PIXEL = 2 / 1080
RED = (0.8, 0.4, 0.2, 1.0)

ART = [(0.17 + 0.33 * math.cos(i * math.pi / 3 + 0.2), 0.05 + 0.27 * math.sin(i * math.pi / 3 + 0.2)) for i in range(6)]
LINE = [(-0.8, -0.13), (-0.21, 0.11), (0.33, -0.04), (0.83, 0.09)]
BOX = [(-0.93, -0.75), (0.85, -0.8), (0.9, 0.85), (-0.8, 0.8)]
# What the shape is on frame 10.
BENT = {
    "a squeezed line": [(-0.918, -0.082), (-0.21, 0.11), (0.225, 0.116), (0.83, 0.09)],
    "a pulled line": [(-0.613, -0.231), (-0.21, 0.11), (0.201, -0.048), (0.723, 0.015)],
    "a cage": [(-0.93, -0.75), (0.95, -0.6), (0.9, 0.85), (-1.0, 0.95)],
}


def scene(bend, fill):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0
    wm.set_draw(line_width=0.01, fill_color=RED)
    art = layers.active
    art.name = "Art"
    art.add_curve(ART, closed=True, fill=fill)
    cage = bend == "a cage"
    ops.mesh.select_none()
    ops.layer.select_none()
    assert ops.layer.new() == FIN
    by = layers.active
    by.name = "By"
    by.add_curve(BOX if cage else LINE, closed=cage, fill=False)
    ops.mesh.select_none()
    ops.layer.select_none()
    layers.active = layers["Art"]
    assert ops.object.modifier_add(type="CAGE_DEFORM" if cage else "CURVE_DEFORM") == FIN
    # (Precision as fine as the shifts looked for.)
    layers["Art"].modifier_set(0, layer="By", shape=layers["By"].shapes[0][0], precision=0.0002, resample_self=False,
                               **({"cage_method": "MEAN_VALUE"} if cage else {}))
    doc.frame_current = 10
    for i, p in enumerate(BENT[bend]):
        layers["By"].set_point(i, p)
    doc.frame_current = 0
    doc.frame_current = 10
    wm.set_edit_mode("EDIT_FRAME_0")
    # (An undo step of all that.)
    ops.mesh.select_all()
    ops.mesh.select_none()
    return layers["Art"]


def shown(frame, steps=6):
    """The outlines as they are drawn on `frame`."""
    doc.frame_current = frame
    art, out = layers["Art"], []
    for i in range(len(art.shapes)):
        points, closed = art.evaluated_outline(i, steps if frame else 24)
        out.append(points + points[:1] if closed else points)
    doc.frame_current = 10
    wm.set_edit_mode("EDIT_FRAME_0")
    return out


def to_side(p, a, b):
    vx, vy = b[0] - a[0], b[1] - a[1]
    size = vx * vx + vy * vy
    t = min(max(((p[0] - a[0]) * vx + (p[1] - a[1]) * vy) / size, 0.0), 1.0) if size > 1e-18 else 0.0
    return math.hypot(p[0] - a[0] - t * vx, p[1] - a[1] - t * vy)


def off(places, outlines):
    """How far the places are from the outlines, at most, in pixels."""
    return max(min(to_side(p, o[i - 1], o[i]) for o in outlines for i in range(1, len(o))) for p in places) / PIXEL


for bend in BENT:
    for mode, fill in (("FILL_PEN", True), ("FILL_ERASER", True), ("STROKE_ERASER", False)):
        art = scene(bend, fill)
        before, rest = shown(10)[0], shown(0)[0]
        # Across the outline at its right end, near a point.
        right = max(before)
        ends = (right[0] - 0.05, right[1]), (right[0] + 0.12, right[1])
        ops.wm.tool_draw(mode=mode)
        wm.set_draw(fill_size=0.08, line_width=0.08, fill_color=RED, stabilize_window=0)
        steps = wm.undo_history()[1]
        rows = ";".join("%r,%r,1.0,%r" % (ends[0][0] + (ends[1][0] - ends[0][0]) * i / 19, ends[0][1], 0.008 * i)
                        for i in range(20))
        assert ops.draw.stroke(samples=rows, pixel=repr(PIXEL)) == FIN
        assert wm.undo_history()[1] == steps + 1
        assert len(layers["Art"].points) != len(ART), (bend, mode, "did nothing")
        after = shown(10)
        away = [p for p in before if to_side(p, *ends) > 0.06]
        assert len(away) > 30
        assert off(away[::5], after) < 1.0, (bend, mode, "what is away from the stroke moved by", off(away[::5], after))
        # At rest too, the rest of the cut edge with it: this side of where the stroke went.
        left = [p for p in rest if p[0] < 0.44]
        assert off(left, shown(0)) < 0.1, (bend, mode, "at rest it moved by", off(left, shown(0)))
        ops.ed.undo()
        assert len(layers["Art"].points) == len(ART), (bend, mode)
        assert shown(10)[0] == before and shown(0)[0] == rest, (bend, mode, off(before, shown(10)), off(rest, shown(0)))
        ops.ed.redo()
        assert shown(10) == after

print("paint edit frame zero curve tests passed")
