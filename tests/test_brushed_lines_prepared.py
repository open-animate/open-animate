"""Brushed lines are made with every other drawing before a render, over the CPU's cores (prepare_drawings), not one at
a time as each is drawn or as a partial render works out where it changed: on a first visit to a frame their stamps
and Inside line placement were most of the time (a test rig: frames of 95 to 114 ms on a first visit, its hair alone
18 ms), made one layer after another on the main thread. What a view shows is what a fresh renderer draws.

Background runs have no GL: there this only says it was skipped. Run it in a window (a private copy, over remote
control) for the real check:
    OpenAnimate --python tests/test_brushed_lines_prepared.py
"""

import oanim
from oanim import _oanim

ops = oanim.ops
W, H = 320, 240


def shown():
    """A kept renderer, as a view: each layer touched, as when the frame changes."""
    return _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, touch=True)[0]


def fresh():
    return _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True)[0]


def apart(a, b):
    return max(abs(x - y) for x, y in zip(a, b))


ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document
doc.frame_current = 0
PS = 2.0 / doc.height
ZOOM = H / 2.0
if _oanim.render_kept(W, H, ZOOM, 0.0, 0.0) is None:
    print("brushed lines prepared: no OpenGL here, skipped")
else:
    # Three boxes with brushed lines (the Ink tool's brush), placed Inside, each bent on frame 5.
    layers = []
    for n in range(3):
        assert ops.layer.new() == {"FINISHED"}
        ops.draw.preset_load(name="Ink")
        layer = oanim.data.layers.active
        x0 = -0.9 + 0.6 * n
        assert layer.add_primitive("BOX", [(x0, -0.4), (x0 + 0.45, 0.4)], fill=True)
        layer.set_shape_style(0, line=(0.1, 0.2 + 0.3 * n, 0.6, 1.0), line_width=12.0 * PS, line_align="INSIDE")
        assert _oanim.layer_shape_style(layer._id, 0)["brush"], "a brushed line"
        layers.append(layer)
    doc.auto_key = True
    doc.frame_current = 5
    for layer in layers:
        oanim.data.layers.active = layer
        x, y = layer.shown()[0][1]  # (frame 5 worked out, so the move keys it there)
        layer.set_point(1, (x + 0.08, y + 0.15))
    doc.frame_current = 0
    rest = layers[0].shown()[0][1]
    doc.frame_current = 5
    assert layers[0].shown()[0][1] != rest, "keyed on frame 5"
    # Frame 0 seen, then frame 5 for the first time and frame 0 again: every brushed line made before the render.
    doc.frame_current = 0
    shown()
    for n, frame in enumerate((5, 0, 5)):
        doc.frame_current = frame
        start = _oanim.brushed_lines_made_alone()
        placed = _oanim.aligned_lines_made()
        picture = shown()
        if n == 0:
            # Frame 5 is new: its lines were made (and placed) for this render.
            assert _oanim.aligned_lines_made() >= placed + len(layers), ("lines made anew", _oanim.aligned_lines_made() - placed)
        assert _oanim.brushed_lines_made_alone() == start, ("made with the rest", frame,
                                                             _oanim.brushed_lines_made_alone() - start)
        assert apart(picture, fresh()) <= 1, ("as a fresh renderer draws it", frame)
    print("brushed lines prepared ok")
