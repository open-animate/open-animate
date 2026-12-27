"""A drawing with no shapes covers nothing (scene_renderer.cc's layer_region).

A group or switch often holds an empty drawing (a layer just made, a frame left blank). Never drawn, it counted as
unknown, so anywhere: its group's masks were worked out over the whole canvas, most of what a masked rig cost the
graphics card, and any change in the group drew everything again. A Gradient layer has no shapes either, but fills the
frame: it still counts as anywhere.

A small change beside an empty drawing, in a faded group: only its part of the canvas is drawn again, and the picture
is what drawing it from nothing gives. The gradient in a masked group shows, before and after a change.

The pictures need GL: background runs only build the scene. Run it in a window (a private copy, over remote control):
    OpenAnimate --python tests/test_empty_drawing_region.py
"""

import oanim
from oanim import _oanim

layers = oanim.data.layers
ops = oanim.ops
W, H, ZOOM = 800, 600, 40.0


def shape(kind, name, x0, y0, x1, y1, color, hidden=False):
    ops.layer.new()
    l = layers.active
    l.name = name
    assert l.add_primitive(kind, [(x0, y0), (x1, y1)], fill=True)
    l.set_shape_style(0, fill=color, has_outline=False)
    l.visible = not hidden
    return l


def grouped(name, *members, mask=True):
    for i, l in enumerate(members):
        if i == 0:
            layers.active = l
        l.selected = True
    for l in layers.all():
        l.selected = l.name in [m.name for m in members]
    assert ops.layer.group() == {"FINISHED"}
    g = layers.active
    assert g.type == "GROUP", g.type
    g.name = name
    assert not mask or ops.mask.add(sources="area", mode="ADD") == {"FINISHED"}
    return g


def pixel(image, x, y):
    i = (int(H * 0.5 + y * ZOOM) * W + int(W * 0.5 + x * ZOOM)) * 4
    return tuple(image[i:i + 4])


assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
shape("BOX", "back", -9.0, -7.0, 9.0, 7.0, (0.2, 0.3, 0.6, 1.0))
shape("CIRCLE", "area", -2.0, -2.0, 2.0, 2.0, (1.0, 1.0, 1.0, 1.0), hidden=True)
spot = shape("CIRCLE", "spot", -1.0, -1.0, 0.5, 0.5, (0.9, 0.4, 0.1, 1.0))
ops.layer.new()
empty = layers.active
empty.name = "empty"
# (Faded, so the group is drawn as one, its layers together: no mask bounds where it can show.)
grouped("faded", spot, empty, mask=False).opacity = 0.8
if _oanim.render_kept(64, 48, ZOOM, 0.0, 0.0) is None:
    print("empty drawing region: no OpenGL here, pictures skipped")
else:
    for solid in (True, False):
        for _ in range(3):
            before = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, solid=solid, renderer=50 + solid)[0]
        layers["spot"].location_x += 0.5
        after, box = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, solid=solid, renderer=50 + solid)
        assert after != before, "the spot moved"
        assert box is not None, "only the change is drawn again, the empty drawing beside it or not"
        assert (box[2] - box[0]) * (box[3] - box[1]) < W * H / 8, box
        fresh = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, solid=solid, fresh=True)[0]
        assert after == fresh, "as drawn from nothing"

    # A gradient has no shapes and fills the camera's frame (2 high) all the same.
    layers.active = layers["back"]
    assert ops.layer.new_gradient(x1="-1.3", y1="0", x2="1.3", y2="0", color1="#d0306a", color2="#ffd27a") == {"FINISHED"}
    gradient = layers.active
    gradient.name = "gradient"
    grouped("gradient masked", gradient)
    layers.active = layers["gradient masked"]
    for solid in (True, False):
        gradient = layers["gradient"]
        gradient.visible = False
        without = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, solid=solid, renderer=60 + solid)[0]
        gradient.visible = True
        shown = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, solid=solid, renderer=60 + solid)[0]
        assert pixel(shown, -1.2, 0.0) != pixel(without, -1.2, 0.0), "the gradient shows inside its group's mask"
        assert pixel(shown, 5.0, 4.0) == pixel(without, 5.0, 4.0), "and not outside it"
        assert shown == _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, solid=solid, fresh=True)[0], "as drawn from nothing"
print("empty drawing region ok")
