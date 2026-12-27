"""Images of part of the canvas (SceneRenderer::acquire_placed_target).

A layer drawn into an image of its own before it is laid on (Alpha Masks and their masking layers, Line: Under's
lines, a faded group, a blend mode, a faded drawing) has an image only the size of what it draws, placed where that is
on the canvas, not one the canvas's size: zoomed out past the camera, a test rig's two eye irises (Alpha-masked groups
around Alpha-masked gradients) took six canvas-sized images of about 230 MB each, and its zoom stalled while the card
made and deleted them. A region over half the canvas still takes a canvas-sized image.

Each scene is drawn with them off (`_oanim.placed_images(False)`, the canvas's own images as before) and on: the same
picture. (Two pixels in a million may differ by one level: the GPU places a line's edge from a viewport moved by the
image's place.)

The pictures need GL: background runs only check the switch. Run it in a window (a private copy, over remote control):
    OpenAnimate --python tests/test_placed_images.py
"""

import oanim
from oanim import _oanim

layers = oanim.data.layers
ops = oanim.ops
W, H = 800, 600
ZOOM = 20.0  # pixels a document unit: the view is 40 units across


def square(name, x0, x1, y0=None, y1=None, color=(1.0, 0.0, 0.0, 1.0), opacity=1.0, line=None, hidden=False):
    ops.layer.new()
    l = layers.active
    l.name = name
    y0 = x0 if y0 is None else y0
    y1 = x1 if y1 is None else y1
    assert l.add_primitive("BOX", [(x0, y0), (x1, y1)], fill=True)
    style = {"fill": color}
    if line is None:
        style["has_outline"] = False
    else:
        style["line"], style["line_width"] = line
    l.set_shape_style(0, **style)
    l.opacity = opacity
    l.visible = not hidden
    return l


def into(layer, group):
    layers.active = layer
    assert ops.layer.move_to_group(group=str(group.id)) == {"FINISHED"}


def new_group(name):
    assert ops.layer.new_group() == {"FINISHED"}
    g = layers.active
    g.name = name
    return g


def alpha_mask(layer, source, **settings):
    layers.active = layer
    assert ops.mask.add(sources=source, mode="ADD", kind="ALPHA", **settings) == {"FINISHED"}


def compare(label, views=((0.0, 0.0), (9.0, 6.0), (-17.0, 0.0)), least=1):
    """The scene with placed images off, then on, at each view (pans putting it half off the canvas too); at least
    `least` images of part of the canvas taken a render (where on screen; one taken the canvas's size counts none)."""
    for (x, y) in views:
        _oanim.placed_images(False)
        off = _oanim.render_kept(W, H, ZOOM, x, y, fresh=True)[0]
        before = _oanim.placed_images(True)
        on = _oanim.render_kept(W, H, ZOOM, x, y, fresh=True)[0]
        taken = _oanim.placed_images() - before
        assert taken >= (least if (x, y) != (-17.0, 0.0) else 1), (label, (x, y), "images of part of the canvas taken",
                                                                   taken, least)
        if off == on:
            continue
        differ = [i for i in range(0, len(off), 4) if off[i:i + 4] != on[i:i + 4]]
        most = max(abs(off[i + k] - on[i + k]) for i in differ for k in range(4))
        assert len(differ) <= 4 and most <= 1, (label, (x, y), "pictures differ", len(differ), most,
                                               [(i // 4 % W, i // 4 // W, list(off[i:i + 4]), list(on[i:i + 4]))
                                                for i in differ[:6]])


def counted(label):
    """A single masking layer's card, its mask worked out in images of its own and read from the layer's picture."""
    _oanim.mask_images_taken(False)
    compare(label, least=5)
    _oanim.mask_images_taken(True)
    compare(label + ", its picture the mask", least=2)


# --- The switch: on by default, a count of images taken ----------------------------------------------------------
assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
assert _oanim.placed_images(True) >= 0
# (An image a picture, to count them: small ones share one otherwise, tests/test_picture_slots.py.)
_oanim.picture_slots(False)
# Alpha Masks of solid shapes go through the stencil, with no images (test_alpha_masks_stencil.py): all pictured here.
_oanim.alpha_masks_stencil(False)
# Line: Under of solid layers goes through a depth mark, with no images (test_under_lines_marked.py): pictured here.
_oanim.under_lines_marked(False)
if _oanim.render_kept(64, 48, ZOOM, 0.0, 0.0) is None:
    print("placed images: no OpenGL here, pictures skipped")
else:
    # Nothing that needs an image of its own: none taken.
    square("plain", -2.0, 2.0)
    n = _oanim.placed_images()
    _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True)
    assert _oanim.placed_images() == n, "a plain layer takes none"

    # --- A gradient (filling the camera frame) Alpha-masked by a hidden shape: as small as the shape. Hidden, the shape
    # was made only when its mask was drawn, so where it is wasn't known and the gradient took an image the canvas's size.
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    square("spot", -2.0, 1.0, -1.0, 2.5, hidden=True)
    assert ops.layer.new_gradient(x1="-3", y1="-3", x2="3", y2="3") == {"FINISHED"}
    alpha_mask(layers.active, "spot")
    # (Five a render, the mask worked out in images of its own: the gradient's own among them, a canvas-sized one without
    # it. Two with the mask read from the shape's picture, test_mask_images_taken.py: that and the gradient's.)
    counted("gradient masked by a hidden shape")
    # By a group whose shape is hidden: an Alpha Mask draws its layers shown or hidden, so the group's region is the
    # hidden shape's, not nothing (an image of nothing lost the gradient).
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    assert ops.layer.new_gradient(x1="-3", y1="-3", x2="3", y2="3") == {"FINISHED"}
    masked = layers.active
    holder = new_group("holder")
    inner = square("inner", -2.0, 1.0, -1.0, 2.5, hidden=True)
    into(inner, holder)
    assert holder.parent is None and masked.parent is None, "the gradient outside the group"
    alpha_mask(masked, "holder")
    counted("gradient masked by a group with a hidden shape")

    # --- An eye: a white with a dark line, an iris group Alpha-masked by it, in it a gradient Alpha-masked by a pupil.
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    square("white", -3.0, 3.0, -2.0, 2.0, color=(1.0, 1.0, 1.0, 1.0), line=((0.1, 0.05, 0.0, 1.0), 0.3))
    square("white_mask", -3.0, 3.0, -2.0, 2.0, color=(1.0, 1.0, 1.0, 1.0), hidden=True)
    square("pupil", -1.0, 1.4, -1.5, 1.5, color=(1.0, 1.0, 1.0, 0.8), hidden=True)
    iris = new_group("iris")
    disc = square("disc", -1.5, 1.5, -2.5, 2.5, color=(0.2, 0.5, 0.9, 1.0))
    into(disc, iris)
    assert ops.layer.new_gradient(x1="-2", y1="-2", x2="2", y2="2") == {"FINISHED"}
    gradient = layers.active
    into(gradient, iris)
    alpha_mask(gradient, "pupil")
    alpha_mask(iris, "white_mask")
    compare("eye")

    # The white's line drawn again over what is masked inside it (Line: Under), as Bangs' hair over the face.
    face = square("face", -6.0, 6.0, -5.0, 5.0, color=(0.9, 0.8, 0.7, 1.0), line=((0.0, 0.0, 0.0, 1.0), 0.5))
    hair = square("hair", -7.0, 7.0, 3.0, 8.0, color=(0.3, 0.2, 0.6, 1.0), line=((0.1, 0.0, 0.2, 1.0), 0.6))
    layers.active = hair
    assert ops.mask.add(sources="face", mode="ADD", line="UNDER") == {"FINISHED"}
    compare("line under")

    # --- A faded group (two squares overlapping); then with an Alpha mask inside: placed images inside a placed image.
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    square("under_group", -6.0, 0.0, color=(0.9, 0.7, 0.2, 1.0))
    a = square("a", -4.0, 1.0, color=(1.0, 0.2, 0.1, 1.0))
    b = square("b", -1.0, 4.0, color=(0.1, 0.6, 0.2, 1.0), line=((0.0, 0.0, 0.0, 1.0), 0.4))
    square("mask_b", -2.0, 2.5, hidden=True)
    faded = new_group("faded")
    into(a, faded)
    into(b, faded)
    faded.opacity = 0.5
    compare("faded group")
    alpha_mask(b, "mask_b")
    compare("faded group, masked inside")
    # Blended (the group as one image, laid on by its mode), over the square under it.
    faded.opacity = 1.0
    faded.blend_mode = "SCREEN"
    compare("blended group")

    # --- A blend mode on a layer: what it is laid on read from the canvas, resolved while the layer's image is bound.
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    square("under", -5.0, 5.0, color=(0.9, 0.7, 0.2, 1.0))
    multiply = square("multiply", -2.0, 6.0, color=(0.3, 0.5, 0.9, 1.0), line=((0.0, 0.0, 0.0, 1.0), 0.3))
    multiply.blend_mode = "MULTIPLY"
    compare("blend mode")

    # --- A faded drawing: its line over its fill, laid on as one.
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    square("back", -5.0, 5.0, color=(0.2, 0.2, 0.2, 1.0))
    square("ghost", -3.0, 3.0, color=(1.0, 1.0, 0.0, 1.0), opacity=0.4, line=((1.0, 0.0, 0.0, 1.0), 0.8))
    compare("faded drawing")

    # Over half the canvas: the canvas's own image, none of part of it.
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    square("big", -19.0, 19.0, -14.0, 14.0, color=(1.0, 1.0, 0.0, 1.0), opacity=0.4)
    n = _oanim.placed_images()
    _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True)
    assert _oanim.placed_images() == n, "over half the canvas: the canvas's own"
_oanim.placed_images(True)
_oanim.picture_slots(True)
_oanim.alpha_masks_stencil(True)
_oanim.under_lines_marked(True)
print("placed images ok")
