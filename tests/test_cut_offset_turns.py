"""A line narrowed where it is cut (Trim to Line Art with Thin, an eraser with Eraser Edge ends) has its points there moved
off its middle, so that its side lies along the edge: on another frame, where the line is keyed turned, they are moved off it
the way it is turned there. They were moved the same way on every frame, across the line on one and along it on another, which
bent its end.

Run with:  OpenAnimate --background --python tests/test_cut_offset_turns.py
"""

import math

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
FIN = {'FINISHED'}


def fresh(whole, keyed_frame=12):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.auto_key = True
    walls = layers.active
    walls.add_curve([(-0.3, -0.25), (0.3, -0.25), (0.3, 0.25), (-0.3, 0.25)], closed=True)
    walls.line_art = True
    assert ops.layer.new() == FIN
    layer = layers.active
    layer.key_whole_drawing = whole
    layer.add_curve([(-0.5, -0.1), (0.0, 0.3), (0.45, 0.2)])
    layer.set_shape_style(0, line_width=0.12)
    return layer


def turn(layer, frame):
    doc.frame_current = frame
    ops.mesh.select_all()
    assert ops.mesh.rotate(angle="90") == FIN


def places(layer, frame):
    """The line's points on `frame`, and its handles' ends."""
    doc.frame_current = frame
    points, out = [p[:2] for p in layer.points], []
    for c in range(layer.curve_count):
        for p, (_, *ends) in zip(layer.curve_points(c), layer.curve_handles(c)):
            out += [points[p], *ends]
    return out


def turned(a, b):
    """`b` is `a` turned a quarter, about whichever place."""
    by = (b[0][0] + a[0][1], b[0][1] - a[0][0])
    return max(math.dist((-y + by[0], x + by[1]), q) for (x, y), q in zip(a, b))


def trimmed():
    ops.mesh.select_all()
    assert ops.mesh.trim_to_line_art(thin="1") == FIN


def erased():
    ops.mesh.select_none()
    ops.wm.tool_draw(mode="STROKE_ERASER")
    wm.set_draw(line_width=0.1, stabilize_window=0, erase="LINES", erase_line="TOUCHED", erase_ends="ERASER_EDGE")
    rows = ";".join("%r,%r,1.0,%r" % (0.1 + 0.002 * i, 0.5 - 0.015 * i, 0.008 * i) for i in range(30))
    assert ops.draw.stroke(samples=rows, pixel=repr(2.0 / 1080)) == FIN


for what in (trimmed, erased):
    for whole in (True, False):
        for mode in ("frame 0", "EDIT_FRAME_0"):
            layer = fresh(whole)
            count = layer.point_count
            turn(layer, 12)
            if mode == "frame 0":
                doc.frame_current = 0
            else:
                # Turned back on frame 20, where the line lies as it was drawn: cut there.
                doc.frame_current = 20
                ops.mesh.select_all()
                assert ops.mesh.rotate(angle="-90") == FIN
                wm.set_edit_mode(mode)
            what()
            assert layer.point_count > count and min(layer.radii) < 0.7, (what.__name__, whole, mode, "narrowed nothing")
            off = turned(places(layer, 0), places(layer, 12))
            assert off < 3e-3, (what.__name__, whole, mode, "bent by", off)
print("Cut offset turns tests passed", flush=True)
