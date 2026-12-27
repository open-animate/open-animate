"""Renderers share their scratch images. A render draws masks, groups and soft-edged layers in images of the render's
size besides its picture; between renders a renderer now keeps only its picture and gives the rest back to spares any
renderer can take (gpu::TargetDesc::loose), so four views no longer hold four sets (some 3 GB of an 8 GB card with
a test rig, the driver moving images out to make room: 0.1 to 3 second frames). A spare a little bigger than a render
needs is taken too (a view a pixel wider), drawn and read only in the part the render uses: each renderer's picture is
what a renderer of its own draws.

Background runs have no GL: there this only says it was skipped. Run it in a window (a private copy, over remote
control) for the real check:
    OpenAnimate --python tests/test_render_target_pool.py
"""

import oanim
from oanim import _oanim

layers = oanim.data.layers
ops = oanim.ops
W, H = 400, 240
ZOOM = 30.0
TARGET_KINDS = ("multisampled targets", "plain targets", "depth and stencil", "resolved targets", "spare targets")


def square(name, x0, x1, hidden=False, color=(1.0, 0.0, 0.0, 1.0), opacity=1.0):
    ops.layer.new()
    l = layers.active
    l.name = name
    assert l.add_primitive("BOX", [(x0, x0), (x1, x1)], fill=True)
    l.set_shape_style(0, fill=color, line=(0.1, 0.1, 0.1, 1.0), line_width=0.08)
    l.visible = not hidden
    l.opacity = opacity
    return l


def scene():
    """A square masked by a hidden one's shape and a soft one's alpha, at half opacity, over a gradient: drawn with
    scratch images for its masks and its opacity."""
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    assert ops.layer.new_gradient(x1="-3", y1="-2", x2="3", y2="2") == {'FINISHED'}
    square("head", -2.5, 2.5, hidden=True)
    square("soft", -1.5, 1.0, hidden=True, opacity=0.5)
    art = square("art", -3.0, 3.0, color=(0.2, 0.6, 0.9, 1.0), opacity=0.6)
    layers.active = art
    assert ops.mask.add(sources="head", mode="ADD") == {"FINISHED"}
    assert ops.mask.add(sources="soft", mode="SUBTRACT", kind="ALPHA") == {"FINISHED"}


def held():
    """Bytes held in render targets and spares, and how many of them."""
    m = _oanim.gpu_memory()
    return sum(m[k][0] for k in TARGET_KINDS if k in m), sum(m[k][1] for k in TARGET_KINDS if k in m)


def render(renderer, width=W, height=H, fresh=False):
    got = _oanim.render_kept(width, height, ZOOM, 0.1, -0.2, fresh=fresh, touch=not fresh, renderer=renderer)
    return got[0]


def apart(a, b):
    return max(abs(x - y) for x, y in zip(a, b))


if _oanim.render_kept(W, H, ZOOM, 0.0, 0.0) is None:
    print("render target pool: no OpenGL here, skipped")
else:
    # Scratch images the render's size (images of part of the canvas, placed_images, are made for small regions and
    # have tests of their own).
    _oanim.placed_images(False)
    scene()
    # Renderers 1 to 4 (0 is other tests'), each a little narrower and shorter than the one before: the same spares,
    # what the first gave back (other tests' spares of other sizes may be taken first, so one renderer bigger than the
    # first could miss them and make its own).
    sizes = [(W + 30, H + 12), (W + 7, H + 3), (W + 1, H), (W, H)]
    render(1, *sizes[0])
    one, _ = held()
    # Its scratch images wait as spares for the next render, any renderer's, rather than being made again each time.
    assert _oanim.gpu_spares(), "scratch kept as spares"
    picture = 4 * (4 + 4) * W * H + 4 * W * H  # a picture's samples, its depth and stencil, and its image
    for n, (w, h) in enumerate(sizes[1:], start=2):
        render(n, w, h)
    four, count = held()
    # Each renderer more holds its picture, not another set of scratch images.
    grown = four - one
    assert grown <= 3 * picture * 1.25, ("only their pictures more", grown / 2**20, picture / 2**20)
    # Each picture is what a renderer of its own draws, again after the others have used the spares.
    for _ in range(2):
        for n, (w, h) in enumerate(sizes, start=1):
            shot = render(n, w, h)
            truth = render(0, w, h, fresh=True)
            assert len(shot) == w * h * 4
            assert apart(shot, truth) <= 1, ("as drawn alone", n, (w, h), apart(shot, truth))
    again, _ = held()
    assert again <= four * 1.05, ("nothing more held drawing them again", again / 2**20, four / 2**20)
    _oanim.placed_images(True)
    print("render target pool ok")
