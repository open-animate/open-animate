"""Affects: Lines with Line Ends: Sliced. The masked layer's lines are cut at the edge, pixel for pixel, and its fills
are left whole. A brushed line is drawn into an image of its own and laid on after: laid on under the fills' stencil
(which leaves Lines-only masks out, so fills aren't cut), the line wasn't cut either.

Run with:  OpenAnimate --python tests/test_mask_lines_sliced.py   (needs a window: no GL in a background run)
"""

import oanim
from oanim import _oanim

layers = oanim.data.layers
ops = oanim.ops

W = H = 160
ZOOM = 20.0  # pixels a document unit: the view is 8 units across, centred on 0


def box(name, x0, y0, x1, y1, color, line=None):
    ops.layer.new()
    l = layers.active
    l.name = name
    assert l.add_primitive("BOX", [(x0, y0), (x1, y1)], fill=True)
    style = {"fill": color}
    if line is None:
        style["has_outline"] = False
    else:
        style["line"], style["line_width"] = line
    l.set_shape_style(0, **style)
    return l


def scene():
    """head (blue, -2..1, no line) under ear (red, 0..2, a black line), which cuts its lines where head's fill is."""
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    oanim.data.document.frame_current = 0
    box("head", -2.0, -2.0, 1.0, 1.0, (0.0, 0.0, 1.0, 1.0))
    ear = box("ear", 0.0, 0.0, 2.0, 2.0, (1.0, 0.0, 0.0, 1.0), line=((0.0, 0.0, 0.0, 1.0), 0.3))
    layers.active = ear
    assert ops.mask.add(sources="head", mode="SUBTRACT", shape="FILLS_ONLY") == {"FINISHED"}
    assert ops.mask.set(index=0, cuts="LINES", end_lines="0") == {"FINISHED"}
    assert ear.masks[0]["cuts"] == "LINES" and ear.masks[0]["end_lines"] is False
    return ear


def colour_at(x, y, solid):
    """The render's colour at (x, y) (document space)."""
    pixels, _ = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, solid=solid)
    px, py = int(W / 2 + x * ZOOM), int(H / 2 - y * ZOOM)  # rows top first
    return tuple(pixels[(py * W + px) * 4 + c] for c in range(3))


def dark(c):
    return max(c) < 80


def red(c):
    return c[0] > 200 and c[1] < 60 and c[2] < 60


if _oanim.render_kept(W, H, ZOOM, 0.0, 0.0) is None:
    print("test_mask_lines_sliced: skipped (no GL in a background run)")
else:
    ear = scene()
    for solid in (False, True):
        how = "Solid" if solid else "Rendered"
        # ear's left edge: inside head's fill (y 0..1) cut, ear's fill showing there; outside it (y 1..2) kept.
        assert red(colour_at(0.05, 0.5, solid)), (how, "the line is cut inside head", colour_at(0.05, 0.5, solid))
        assert dark(colour_at(0.0, 1.5, solid)), (how, "the line is kept outside head", colour_at(0.0, 1.5, solid))
        # ear's bottom edge the same: cut over head (x 0..1), kept past it.
        assert red(colour_at(0.5, 0.05, solid)), (how, "the bottom line is cut inside head")
        assert dark(colour_at(1.5, 0.0, solid)), (how, "the bottom line is kept outside head")
        # Lines only: ear's fill shows over head.
        assert red(colour_at(0.5, 0.5, solid)), (how, "ear's fill is whole")
        # With the mask off, the line is there.
        assert ops.mask.set(index=0, enabled="0") == {"FINISHED"}
        assert dark(colour_at(0.05, 0.5, solid)), (how, "unmasked, the line shows", colour_at(0.05, 0.5, solid))
        assert ops.mask.set(index=0, enabled="1") == {"FINISHED"}

    # Affects All, Sliced, as before: fill and line both cut, head's blue showing.
    assert ops.mask.set(index=0, cuts="ALL") == {"FINISHED"}
    c = colour_at(0.05, 0.5, False)
    assert c[2] > 200 and c[0] < 60, ("All cuts the line and the fill", c)
    print("test_mask_lines_sliced passed")
