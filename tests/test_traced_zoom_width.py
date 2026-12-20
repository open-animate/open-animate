"""A Traced line keeps its width as the view zooms in: zoomed in past the document's pixels its stamps are laid in the
screen's (traced_line_pixel), and the Round tip's edge, which makes the stamp narrower by some pixels,
takes off as much as it does in the document's pixels, not as many of the finer ones, so the line is as wide
as rendered at the document's size, within 0.2 of its pixels (it took off a few screen pixels at every zoom, so the
line grew as the view zoomed in: nearly twice as wide at 8 times).

Background runs have no GL: there this only says it was skipped. Run it in a window (a private copy, over remote
control) for the real check:
    OpenAnimate --python tests/test_traced_zoom_width.py
"""

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
W, H = 240, 240


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def width(zoom, cy):
    """The line's width (document units) across the middle column of a render at `zoom` centred on it."""
    pixels, _ = _oanim.render_kept(W, H, zoom, 0.0, cy, fresh=True)
    def alpha(x, y):
        return pixels[(y * W + x) * 4 + 3]
    line = max(alpha(W // 2, y) for y in range(H))
    assert alpha(W // 2, 0) == 0 and line > 200, (alpha(W // 2, 0), line)
    covered = sum(alpha(W // 2, y) / line for y in range(H))
    return covered / zoom


ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document
doc.frame_current = 0
PS = 2.0 / doc.height
if _oanim.render_kept(W, H, doc.height / 2.0, 0.0, 0.0) is None:
    print("test_traced_zoom_width: skipped (no GL in a background run)")
else:
    assert ops.layer.new() == {"FINISHED"}
    for edges in (2, 3, 1):
        ops.draw.preset_load(name="Ink")
        tool("stabilizeWindow", 0)
        tool("drawPressure", 1)
        tool("antiAliasPx", {1: 1.5, 2: 2.5, 3: 3.5}[edges])
        wm.set_draw(line_width=12.0 * PS, line_color=(0.2, 0.3, 0.8, 1.0))
        y = 0.3 * (edges - 2)
        rows = ["%r,%r,0.8,%r" % (-0.6 + 0.06 * i, y, 0.012 * i) for i in range(21)]
        assert ops.draw.stroke(samples=";".join(rows), pixel=PS) == {"FINISHED"}
        at_size = width(doc.height / 2.0, y)
        for times in (1.5, 3.0, 8.0):
            zoomed = width(doc.height / 2.0 * times, y)
            assert abs(zoomed - at_size) < 0.05 * at_size, ("Edges", edges, "zoomed", times, zoomed, "at size", at_size)

    # A line ended at a mask's edge is stamped afresh every render rather than kept (its stamps go by where the mask
    # is): it widens as little as a kept one does. The hole is far off the line, so only the way it is stamped changes.
    art = oanim.data.layers.active
    ops.layer.new()
    hole = oanim.data.layers.active
    hole.name = "far hole"
    assert hole.add_primitive("BOX", [(-0.95, 0.85), (-0.85, 0.95)], fill=True)
    hole.set_shape_style(0, has_outline=False)
    hole.visible = False
    oanim.data.layers.active = art
    assert ops.mask.add(layer=str(art.id), sources="far hole", mode="SUBTRACT", end_lines="1") == {"FINISHED"}
    for edges in (2, 3, 1):
        y = 0.3 * (edges - 2)
        at_size = width(doc.height / 2.0, y)
        for times in (1.5, 3.0, 8.0):
            zoomed = width(doc.height / 2.0 * times, y)
            assert abs(zoomed - at_size) < 0.05 * at_size, ("masked, Edges", edges, "zoomed", times, zoomed, "at size", at_size)
    print("Traced line zoom width tests passed")
