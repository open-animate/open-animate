"""A small pictured layer's own picture and its masks' layers' side by side in one image (scene_renderer.cc's
PictureSlots).

Each was drawn into an image of its own and its samples averaged there, which costs the graphics card as much for a few
pixels as for the whole canvas. Now they share one, a slot each, averaged at once.

Only in the viewports: at another place in an image a pixel can round to the next level, so what is exported keeps an
image a picture.

Each scene is drawn with it off (`_oanim.picture_slots(False)`, as before) and on: the same picture to the bit, Rendered
and Solid, whole and as a small change is drawn again over the last picture. The masking layers are bigger than what
they mask, so anything drawn past its slot would land in the next.

The pictures need GL: background runs only check the switch. Run it in a window (a private copy, over remote control):
    OpenAnimate --python tests/test_picture_slots.py
"""

import oanim
from oanim import _oanim

layers = oanim.data.layers
ops = oanim.ops
W, H = 800, 600


def shape(kind, name, x0, y0, x1, y1, color, hidden=False):
    ops.layer.new()
    l = layers.active
    l.name = name
    assert l.add_primitive(kind, [(x0, y0), (x1, y1)], fill=True)
    l.set_shape_style(0, fill=color, has_outline=False)
    l.visible = not hidden
    return l


def compare(label, change=None):
    for solid in (False, True):
        for zoom, x, y in ((20.0, 0.0, 0.0), (20.0, 3.31, 2.17), (61.0, 0.4, -0.3), (400.0, 0.4, -0.3)):
            seen, images = [], []
            for on in (False, True):
                _oanim.picture_slots(on)
                n = _oanim.placed_images()
                r = 40 + on
                first = _oanim.render_kept(W, H, zoom, x, y, solid=solid, renderer=r)[0]
                images.append(_oanim.placed_images() - n)
                again = None
                if change:
                    change(1)
                    again = _oanim.render_kept(W, H, zoom, x, y, solid=solid, renderer=r)
                    change(-1)
                seen.append((first, again))
            assert any(seen[0][0]), (label, "something drawn")
            assert seen[0] == seen[1], (label, "Solid" if solid else "Rendered", zoom, (x, y), "pictures differ")
            if zoom == 20.0:
                assert images[1] < images[0], (label, "fewer images", images)
    exported, images = [], []
    for on in (False, True):
        _oanim.picture_slots(on)
        n = _oanim.placed_images()
        exported.append(_oanim.render_kept(W, H, 20.0, 0.0, 0.0, fresh=True, final=True)[0])
        images.append(_oanim.placed_images() - n)
    assert images[0] > 0 and images[0] == images[1], (label, "an export keeps an image a picture", images)
    assert exported[0] == exported[1], (label, "exports differ")


assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
assert _oanim.picture_slots() is True, "on by default"
assert _oanim.picture_slots(False) is False and _oanim.picture_slots(True) is True
if _oanim.render_kept(64, 48, 20.0, 0.0, 0.0) is None:
    print("picture slots: no OpenGL here, pictures skipped")
else:
    # (Half-clear masking layers, so every mask is pictured and its levels show.)
    shape("BOX", "back", -8.0, -6.0, 8.0, 6.0, (0.2, 0.3, 0.6, 1.0))
    shape("CIRCLE", "a", -7.0, -2.5, 2.0, 2.5, (1.0, 1.0, 1.0, 0.6), hidden=True)
    shape("BOX", "b", -1.0, -7.0, 7.0, 1.3, (0.2, 0.9, 0.4, 0.37), hidden=True)
    shape("CIRCLE", "c", -0.5, -0.5, 9.0, 9.0, (0.2, 0.9, 0.4, 0.8), hidden=True)
    # (A masking layer with a mask of its own, and one drawn as it shows for Clip to Below.)
    target = shape("CIRCLE", "target", -1.5, -1.5, 1.5, 1.5, (0.9, 0.4, 0.1, 0.8))
    spot = shape("CIRCLE", "spot", -4.0, 3.0, -3.0, 4.0, (0.9, 0.9, 0.1, 1.0))

    def masked(label, *cards):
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

        def move(l, by):
            l.location_x += by

        compare(label)
        compare(label + ", the layer moved", lambda s: move(target, s * 0.25))
        compare(label + ", another moved", lambda s: move(spot, s * 0.25))
        compare(label + ", its mask moved", lambda s: move(layers["a"], s * 0.25))

    ADD, SUBTRACT = "ADD", "SUBTRACT"
    masked("one layer added", [{"sources": "a", "mode": ADD}])
    masked("one layer taken away, inverse", [{"sources": "a", "mode": SUBTRACT, "invert": True}])
    masked("three layers as one", [{"sources": "a|b|c", "mode": ADD}])
    masked("two steps, the second inverse", [{"sources": "a", "mode": ADD}, {"sources": "b|c", "mode": ADD, "invert": True}])
    masked("two cards", [{"sources": "a|c", "mode": SUBTRACT}], [{"sources": "b", "mode": SUBTRACT}])
    # The masking layer masked itself, pictured inside the other's slot.
    layers.active = layers["a"]
    assert ops.mask.add(kind="ALPHA", sources="b", mode=ADD) == {"FINISHED"}
    masked("a masking layer with a mask of its own", [{"sources": "a|c", "mode": ADD}])

    # Two groups each holding a layer cut by the same Shape Mask, one group masking the other: the second one's slot
    # holds none of the first one's masks, though they are the same.
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    shape("BOX", "cut", -1.0, -1.0, 1.0, 0.4, (1.0, 1.0, 1.0, 1.0), hidden=True)
    held = []
    for name, color in (("over", (0.2, 0.9, 0.4, 0.6)), ("under", (0.9, 0.4, 0.1, 0.8))):
        shape("CIRCLE", name, -1.5, -1.5, 1.5, 1.5, color)
        assert ops.mask.add(kind="SHAPE", sources="cut", mode=ADD) == {"FINISHED"}
        assert ops.layer.group() == {"FINISHED"}
        held.append(layers.active)
        held[-1].name = name + " group"
    layers.active = held[1]
    assert ops.mask.add(kind="ALPHA", sources="over group", mode=ADD) == {"FINISHED"}
    compare("the same Shape Mask in two slots")
_oanim.picture_slots(True)
print("picture slots ok")
