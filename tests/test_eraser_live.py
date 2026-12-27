"""The erasers and the Trimmer erase as they go: while one drags, the viewport draws the document as its stroke so far
cuts it (draw_stroke_cut_shown, from a copy), with no red line of its own. The document itself stays as it was, with
no undo step, until the pen lifts and the whole stroke is cut once, one undo step: what was shown just before is what
it becomes.

The viewport's drag needs the window (checked on a private copy); this checks what it draws from.

Run with:  OpenAnimate --background --python tests/test_eraser_live.py
"""

import oanim
from oanim import _oanim

ops = oanim.ops
layers = oanim.data.layers


def fresh():
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    doc = oanim.data.document
    doc.frame_current = 0
    return 2.0 / doc.height


def rows(points, ps):
    """draw.stroke's samples: (x, y) in document units, a sample every 8 ms."""
    return ";".join("%r,%r,1.0,%r,0.0,0.0" % (x, y, 0.008 * i) for i, (x, y) in enumerate(points))


def zigzag():
    """Down and up across y = 0 three times, between x = -0.5 and 0.5."""
    out = []
    for leg in range(6):
        for k in range(10):
            x = -0.5 + (leg * 10 + k) / 60.0
            y = (0.3 - 0.06 * k) if leg % 2 == 0 else (-0.3 + 0.06 * k)
            out.append((x, y))
    return out


def points(layer):
    return [(p[0], p[1]) for p in layer.points]


def check(mode, setup):
    """`mode`'s stroke shown as it goes equals what it leaves once lifted, and the document waits for the lift."""
    ps = fresh()
    ops.layer.new()
    layer = layers.active
    setup(layer)
    assert ops.wm.tool_draw(mode=mode) == {"FINISHED"}
    oanim.wm.set_draw(fill_size=0.03)
    before = points(layer)
    history = oanim.wm.undo_history()
    samples = rows(zigzag(), ps)
    shown = _oanim.draw_cut_shown(samples, ps, False)
    assert shown is not None, (mode, "the stroke cuts as it goes")
    assert points(layer) == before, (mode, "the document waits for the pen to lift")
    assert oanim.wm.undo_history() == history, (mode, "no undo step while dragging")
    assert shown[layer.id] != before, (mode, "the drawing shown is cut")
    # Its new points rest where they are, as a finished cut's do: a brushed line's stamps and tapers go by that.
    assert _oanim.draw_cut_shown(samples, ps, False, setup=True) == shown, (mode, "new points rest where they are")
    assert ops.draw.stroke(samples=samples, pixel=ps) == {"FINISHED"}
    names, _ = oanim.wm.undo_history()
    assert len(names) == len(history[0]) + 1, (mode, "one undo step at the lift", names)
    assert [(round(x, 6), round(y, 6)) for x, y in points(layer)] == \
        [(round(x, 6), round(y, 6)) for x, y in shown[layer.id]], (mode, "what was shown is what it becomes")
    # A stroke that touches nothing cuts nothing: the document is shown as it is.
    assert _oanim.draw_cut_shown(rows([(0.0, 0.8), (0.1, 0.8), (0.2, 0.8)], ps), ps, False) is None, mode


def line(layer):
    layer.add_curve([(-0.8 + 0.08 * i, 0.0) for i in range(21)], fill=False)
    layer.set_shape_style(0, line_width=0.02, line=(0.0, 0.0, 0.0, 1.0))


def box(layer):
    assert layer.add_primitive("BOX", [(-0.6, -0.15), (0.6, 0.15)], fill=True)
    layer.set_shape_style(0, has_outline=False)


def crossed(layer):
    line(layer)
    for x in (-0.25, 0.25):
        layer.add_curve([(x, -0.5), (x, 0.5)], fill=False)
    for i in range(len(layer.shapes)):
        layer.set_shape_style(i, line_width=0.02, line=(0.0, 0.0, 0.0, 1.0))


check("STROKE_ERASER", line)
check("FILL_ERASER", box)
check("TRIMMER", crossed)

print("eraser_live: ok")
