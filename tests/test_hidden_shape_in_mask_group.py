"""A hidden shape masks from inside a masking group that is faded or blended too (scene_renderer.cc's layer_region).

A masking layer counts shown or hidden. A group with an opacity or a blend mode is drawn into an image as big as what is in
it, and that size was remembered from where hidden layers don't count: the group masked nothing, in a viewport and in what is
exported, or only until another redraw.

The pictures need GL. Run it in a window (a private copy, over remote control):
    OpenAnimate --python tests/test_hidden_shape_in_mask_group.py
"""

import oanim
from oanim import _oanim

layers = oanim.data.layers
ops = oanim.ops
W, H, ZOOM = 400, 300, 40.0


def box(name, x0, y0, x1, y1, color, hidden=False):
    ops.layer.new()
    l = layers.active
    l.name = name
    assert l.add_primitive("BOX", [(x0, y0), (x1, y1)], fill=True)
    l.set_shape_style(0, fill=color, has_outline=False)
    l.visible = not hidden
    return l


def alpha(image, x, y):
    return image[(int(H * 0.5 + y * ZOOM) * W + int(W * 0.5 + x * ZOOM)) * 4 + 3]


assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
hole = box("hole", -1.0, -1.0, 1.0, 1.0, (1.0, 1.0, 1.0, 1.0), hidden=True)
for l in layers.all():
    l.selected = l.name == "hole"
assert ops.layer.group() == {"FINISHED"}
layers.active.name = "holes"
box("other", 3.0, 2.0, 4.0, 3.0, (0.2, 0.3, 0.6, 1.0))
box("sheet", -3.0, -2.0, 3.0, 2.0, (0.9, 0.4, 0.1, 1.0))
assert ops.mask.add(sources="holes", kind="ALPHA", mode="SUBTRACT") == {"FINISHED"}

if _oanim.render_kept(64, 48, ZOOM, 0.0, 0.0) is None:
    print("hidden shape in a mask group: no OpenGL here, pictures skipped")
else:
    for blend, opacity in (("NORMAL", 1.0), ("SCREEN", 1.0), ("NORMAL", 0.999), ("MULTIPLY", 0.999)):
        layers["holes"].blend_mode, layers["holes"].opacity = blend, opacity
        for solid in (False, True):
            image = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, solid=solid, fresh=True)[0]
            assert alpha(image, 2.0, 0.0) == 255, (blend, opacity, solid)
            assert alpha(image, 0.0, 0.0) <= 1, (blend, opacity, solid, alpha(image, 0.0, 0.0))
            for shown in (False, True):
                layers["other"].visible = shown
                kept = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, solid=solid, renderer=70 + solid, touch=True)[0]
                assert alpha(kept, 0.0, 0.0) <= 1, (blend, opacity, solid, shown)
            assert kept == image, "as drawn from nothing"
print("hidden shape in a mask group: ok")
