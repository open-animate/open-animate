"""Alpha Masks read from the image that holds them already (scene_renderer.cc's alpha_mask_steps).

A pictured Alpha Mask was worked out in images of its own: the masking layer's picture, the area it makes, the card's
steps painted on nothing, the cards multiplied together. Where one of those only copies the one before (one masking
layer, one step, one card), the image it would copy is read instead: a third to a half of the images a masked layer
takes, and their resolves, most of a masked rig's work on the graphics card.

Each scene is drawn with it off (`_oanim.mask_images_taken(False)`, every image worked out, as before) and on: the same
picture to the bit, Rendered and Solid, with fewer images. What still needs working out is drawn too: several layers
put together, several steps, several cards, a group of steps, Show All.

The pictures need GL: background runs only check the switch. Run it in a window (a private copy, over remote control):
    OpenAnimate --python tests/test_mask_images_taken.py
"""

import oanim
from oanim import _oanim

layers = oanim.data.layers
ops = oanim.ops
W, H = 800, 600
ZOOM = 20.0  # pixels a document unit


def shape(kind, name, x0, y0, x1, y1, color, hidden=False):
    ops.layer.new()
    l = layers.active
    l.name = name
    assert l.add_primitive(kind, [(x0, y0), (x1, y1)], fill=True)
    l.set_shape_style(0, fill=color, has_outline=False)
    l.visible = not hidden
    return l


def render(x, y, solid):
    return _oanim.render_kept(W, H, ZOOM, x, y, fresh=True, solid=solid)[0]


def compare(label, fewer):
    """Off then on, the same to the bit; `fewer` whether images are saved."""
    for solid in (False, True):
        for x, y in ((0.0, 0.0), (3.31, 2.17)):
            _oanim.mask_images_taken(False)
            n = _oanim.placed_images()
            off = render(x, y, solid)
            worked_out = _oanim.placed_images() - n
            _oanim.mask_images_taken(True)
            n = _oanim.placed_images()
            on = render(x, y, solid)
            read = _oanim.placed_images() - n
            assert any(off), (label, "something drawn")
            differ = sum(1 for i in range(0, len(on), 4) if on[i:i + 4] != off[i:i + 4])
            assert not differ, (label, "Solid" if solid else "Rendered", (x, y), "pixels differ", differ)
            assert read < worked_out if fewer else read == worked_out, (label, "images", worked_out, read)


assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
assert _oanim.mask_images_taken() is True, "on by default"
assert _oanim.mask_images_taken(False) is False and _oanim.mask_images_taken(True) is True
if _oanim.render_kept(64, 48, ZOOM, 0.0, 0.0) is None:
    print("mask images taken: no OpenGL here, pictures skipped")
else:
    # (Half-clear masking layers, so every mask is pictured and its levels show.)
    # (Neither white: a mask goes by how opaque the layer is, not how red.)
    A, B = (0.3, 1.0, 0.7, 0.6), (0.2, 0.9, 0.4, 0.37)
    shape("BOX", "back", -8.0, -6.0, 8.0, 6.0, (0.2, 0.3, 0.6, 1.0))
    shape("CIRCLE", "a", -3.0, -2.5, 2.0, 2.5, A, hidden=True)
    shape("BOX", "b", -1.0, -3.0, 4.0, 1.3, B, hidden=True)
    target = shape("CIRCLE", "target", -4.0, -4.0, 4.0, 4.0, (0.9, 0.4, 0.1, 0.8))

    def masked(label, fewer, *cards):
        """The target with `cards`, each a list of ops.mask.add's options (the first makes the card)."""
        layers.active = target
        while target.masks:
            assert ops.mask.remove(index="0") == {"FINISHED"}
        for steps in cards:
            for i, step in enumerate(steps):
                layers.active = target
                add = {k: v for k, v in step.items() if k != "invert"}
                if i:
                    add["card"] = str(len(target.masks) - 1)
                assert ops.mask.add(kind="ALPHA", **add) == {"FINISHED"}
                if step.get("invert"):
                    assert ops.mask.set(index=str(len(target.masks) - 1), step=str(i), invert="1") == {"FINISHED"}
        compare(label, fewer)

    ADD, SUBTRACT = "ADD", "SUBTRACT"
    masked("one layer added", True, [{"sources": "a", "mode": ADD}])
    masked("one layer added, inverse", True, [{"sources": "a", "mode": ADD, "invert": True}])
    masked("one layer taken away", True, [{"sources": "a", "mode": SUBTRACT}])
    masked("one layer taken away, inverse", True, [{"sources": "a", "mode": SUBTRACT, "invert": True}])
    masked("two layers as one", True, [{"sources": "a|b", "mode": ADD}])
    masked("two layers as one, taken away", True, [{"sources": "a|b", "mode": SUBTRACT}])
    masked("two steps", True, [{"sources": "a", "mode": ADD}, {"sources": "b", "mode": SUBTRACT}])
    masked("two steps, the second inverse", True,
           [{"sources": "a", "mode": ADD}, {"sources": "b", "mode": ADD, "invert": True}])
    masked("two cards", True, [{"sources": "a", "mode": SUBTRACT}], [{"sources": "b", "mode": SUBTRACT}])
_oanim.mask_images_taken(True)
print("mask images taken ok")
