"""Solid's Alpha Masks by layers with masks of their own, through the stencil (scene_renderer.cc's alpha_card_hard).

A masking layer's own masks mask how it shows, not the shape it lends, so a hard masking layer is as hard with masks as
without. Such a card was pictured all the same, an image for each; in Solid it goes through the stencil now, the
picture the same but for the outermost pixels of the cut's edges. Rendered keeps the picture.

The pictures need GL: background runs only check the switch. Run it in a window (a private copy, over remote control):
    OpenAnimate --python tests/test_masks_under_masks.py
"""
import oanim
from oanim import _oanim

ops, layers = oanim.ops, oanim.data.layers
W, H, ZOOM = 800, 600, 40.0


def shape(kind, name, x0, y0, x1, y1, color, hidden=False):
    ops.layer.new()
    l = layers.active
    l.name = name
    assert l.add_primitive(kind, [(x0, y0), (x1, y1)], fill=True)
    l.set_shape_style(0, fill=color, has_outline=False)
    l.visible = not hidden
    return l


def mask(layer, sources, mode, kind="ALPHA", invert=False):
    layers.active = layer
    assert ops.mask.add(kind=kind, sources=sources, mode=mode) == {"FINISHED"}
    if invert:
        assert ops.mask.set(index=str(len(layer.masks) - 1), step="0", invert="1") == {"FINISHED"}


def render(solid, on):
    """The picture, and the images it took."""
    _oanim.masks_under_masks(on)
    n = _oanim.placed_images()
    return _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, solid=solid)[0], _oanim.placed_images() - n


def at(picture, x, y):
    i = ((H // 2 - 1 - int(y * ZOOM)) * W + W // 2 + int(x * ZOOM)) * 4
    return picture[i:i + 4]


def off_by(a, b, least):
    return sum(1 for i in range(0, len(a), 4) if max(abs(a[i + k] - b[i + k]) for k in range(4)) >= least)


assert _oanim.masks_under_masks() is True, "on by default"
assert _oanim.masks_under_masks(False) is False and _oanim.masks_under_masks(True) is True
if ops.wm.read_homefile(confirmed="1") and _oanim.render_kept(64, 48, ZOOM, 0.0, 0.0) is None:
    print("masks under masks: no OpenGL here, pictures skipped")
else:
    WHITE = (1.0, 1.0, 1.0, 1.0)
    for own in ("SHAPE", "ALPHA"):
        for mode, invert in (("ADD", False), ("SUBTRACT", False), ("ADD", True)):
            assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
            shape("BOX", "back", -8.0, -6.0, 8.0, 6.0, (0.2, 0.3, 0.6, 1.0))
            shape("BOX", "inner", -1.0, -1.0, 1.0, 1.0, WHITE, hidden=True)
            cutter = shape("CIRCLE", "cutter", -3.0, -3.0, 3.0, 3.0, WHITE, hidden=True)
            target = shape("BOX", "target", -5.0, -4.0, 5.0, 4.0, (0.9, 0.4, 0.1, 1.0))
            mask(cutter, "inner", "ADD", kind=own)
            mask(target, "cutter", mode, invert=invert)
            what = (own, mode, invert)
            off, pictured = render(True, False)
            on, through = render(True, True)
            assert pictured > 0 and through == 0, (what, "no image in Solid", pictured, through)
            # In the cutter but outside its own mask: the cutter's whole shape counts.
            assert at(on, 2.2, 0.0) == at(on, 0.0, 0.0) == at(off, 2.2, 0.0), (what, "its own mask left out")
            assert at(on, 2.2, 0.0) != at(on, 4.0, 0.0), (what, "the cutter cuts")
            assert off_by(on, off, 128) == 0, (what, "only soft edges differ", off_by(on, off, 128))
            assert off_by(on, off, 1) < 1200, (what, "and few", off_by(on, off, 1))
            a, n = render(False, False)
            b, m = render(False, True)
            assert a == b and n == m > 0, (what, "Rendered as before", n, m)
    # An Alpha Mask from Hide All with every area shut masks nothing, as a Shape Mask does: its layer went altogether. Nor does
    # one whose only area's layer is hidden, with Masks While Hidden off.
    for kind in ("SHAPE", "ALPHA"):
        for change in ({"muted": "1"}, {"hidden_masks": "0"}):
            for solid in (False, True):
                assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
                shape("BOX", "cutter", -1.0, -1.0, 1.0, 1.0, WHITE, hidden=True)
                target = shape("BOX", "target", -5.0, -4.0, 5.0, 4.0, (0.9, 0.4, 0.1, 1.0))
                bare = render(solid, True)[0]
                mask(target, "cutter", "ADD", kind=kind)
                assert target.masks[0]["start"] == "NOTHING"
                assert at(render(solid, True)[0], 3.0, 0.0) != at(bare, 3.0, 0.0), "masked"
                assert ops.mask.set(index="0", step="0", **change) == {"FINISHED"}
                assert render(solid, True)[0] == bare, (kind, change, solid, "nothing left to mask by")
_oanim.masks_under_masks(True)
print("masks under masks ok")
