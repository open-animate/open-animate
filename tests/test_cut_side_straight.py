"""A cut across a fill that turns and grows as a whole is the same cut on every frame, straight sides and all, also where one of
the stroke's own points all but touches the fill's outline: the side from there bowed out or in on the other frames.

Run with:  OpenAnimate --background --python tests/test_cut_side_straight.py
"""

import math

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
FIN = {'FINISHED'}
RED = (0.9, 0.3, 0.2, 1.0)

def places(layer, frame):
    """Every point and both its handles' ends, by curve."""
    doc.frame_current = frame
    points = [p[:2] for p in layer.points]
    return [(points[on], h[1], h[2]) for c in range(layer.curve_count)
            for on, h in zip(layer.curve_points(c), layer.curve_handles(c))]


def cut(k):
    """How far anything of the fill is from where it goes with it, once cut across."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.auto_key = True
    layer = layers.active
    layer.add_primitive("CIRCLE", [(-0.5, -0.35), (0.5, 0.35)], fill=True)
    layer.set_shape_style(0, fill=RED)
    ops.mesh.select_all()
    doc.frame_current = 12
    assert ops.mesh.rotate(angle="100") == FIN
    assert ops.mesh.resize(scale_x="1.3", scale_y="1.3") == FIN
    assert ops.mesh.translate(move_x="0.1", move_y="-0.05") == FIN
    ops.mesh.select_none()
    # What turns, sizes and moves the whole fill, by two of its points (as complex numbers).
    (a, b), (c, d) = ([complex(*q[0]) for q in places(layer, frame)[:2]] for frame in (0, 12))
    by = (d - c) / (b - a)
    doc.frame_current = 0
    ops.wm.tool_draw(mode="FILL_ERASER")
    wm.set_draw(fill_size=0.18, stabilize_window=0)
    way, at = 0.37 * k, 0.0021 * (k % 143) - 0.15
    dx, dy = math.cos(way), math.sin(way)
    rows = ";".join("%r,%r,1.0,%r" % (dx * d - dy * at, dy * d + dx * at, 0.008 * i)
                    for i, d in enumerate(j * 0.03 - 0.3 for j in range(21)))
    assert ops.draw.stroke(samples=rows, pixel=repr(2.0 / 1080)) == FIN
    layer = layers.active
    setup = places(layer, 0)
    return max(abs(c + (complex(*p) - a) * by - complex(*q))
               for was, now in zip(setup, places(layer, 12)) for p, q in zip(was, now))


# (139 and 928 have such a point: two of the first 1,500.)
for k in (0, 1, 2, 3, 57, 139, 928):
    off = cut(k)
    assert off < 5e-3, (k, off)
print("Cut side straight tests passed", flush=True)
