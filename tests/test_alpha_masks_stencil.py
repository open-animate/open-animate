"""Alpha Masks of hard layers through the stencil (scene_renderer.cc's alpha_card_hard).

An Alpha Mask whose masking layers draw only solid or clear pixels (solid fills, plain solid lines or lines Inside over
their own solid fill, full opacity, normal blend, no masks of their own) is the same as a Shape Mask of them As Drawn:
it goes through the stencil with the layer's Shape Masks, sample for sample, and takes no images of its own (four or
five a masked layer before: its picture, the mask's, each card's, each area's and each masking layer's, every render;
a test rig's masked eye gradients doubled its frames' GPU time). Soft ones (a fill or layer not fully opaque, a
gradient, a brushed line not over its fill) are still pictured.

Each scene is drawn with it off (`_oanim.alpha_masks_stencil(False)`: every Alpha Mask pictured, as before) and on:
exactly a Shape Mask of the same layers, and the same picture as before but for the masks' edges: where an edge of the
masked layer crosses one of the mask in the same pixel (the picture multiplies their coverages, the stencil keeps the
samples both cover), a fill's seam (the picture lays it on twice), and the outermost pixels of a masking layer's line,
its soft edge, which a Shape Mask leaves out (a test rig's eyes: 103 of 108352 pixels drawn, by 32-63 levels).

The pictures need GL: background runs only check the switch. Run it in a window (a private copy, over remote control):
    OpenAnimate --python tests/test_alpha_masks_stencil.py
"""

import oanim
from oanim import _oanim

layers = oanim.data.layers
ops = oanim.ops
W, H = 800, 600
ZOOM = 20.0  # pixels a document unit: the view is 40 units across
EDGES = 0


def square(name, x0, x1, y0=None, y1=None, color=(1.0, 0.0, 0.0, 1.0), opacity=1.0, line=None, hidden=False,
           align=None):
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
        if align:
            style["line_align"] = align
    l.set_shape_style(0, **style)
    l.opacity = opacity
    l.visible = not hidden
    return l


def circle(name, cx, cy, r, color=(1.0, 1.0, 1.0, 1.0), hidden=False):
    ops.layer.new()
    l = layers.active
    l.name = name
    assert l.add_primitive("CIRCLE", [(cx - r, cy - r), (cx + r, cy + r)], fill=True)
    l.set_shape_style(0, fill=color, has_outline=False)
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
    assert ops.mask.add(sources=source, mode=settings.pop("mode", "ADD"), kind="ALPHA", **settings) == {"FINISHED"}


def render(x, y, solid=False):
    """Rendered (as every render to a file), or as the viewport's Solid shading draws."""
    return _oanim.render_kept(W, H, ZOOM, x, y, fresh=True, solid=solid)[0]


def shape_twins(masked, kind):
    """Each of `masked`'s Alpha Masks made a Shape Mask (kind SHAPE), or back (ALPHA)."""
    for l in masked:
        layers.active = l
        for i in range(len(l.masks)):
            if l.masks[i]["kind"] != kind:
                assert ops.mask.convert(index=str(i), kind=kind) == {"FINISHED"}


def compare(label, through, edges=EDGES, twins=(), views=((0.0, 0.0), (9.0, 6.0), (-17.0, 0.0)), solid=False):
    """The scene with Alpha Masks all pictured, then through the stencil where they can be, at each view: `through`
    cards gone through the stencil (0: none can), none of part of the canvas taken for them (scenes with `twins`), and the same
    picture but for `edges` pixels more than a level apart (the picture multiplies the coverages of the masked layer's
    edge and the mask's where both cross a pixel, and lays a fill's seam on twice, where the stencil keeps the samples
    covered). Through the stencil, exactly a Shape Mask of the same layers (`twins`: the layers masked, their cards
    made Shape Masks)."""
    worst, shown = [], []
    for (x, y) in views:
        _oanim.alpha_masks_stencil(False)
        off = render(x, y, solid)
        _oanim.alpha_masks_stencil(True)
        before, images = _oanim.alpha_masks_stencil(), _oanim.placed_images()
        on = render(x, y, solid)
        shown.append(on)
        taken = _oanim.alpha_masks_stencil() - before
        assert (taken > 0) == (through > 0), (label, (x, y), "cards through the stencil", taken)
        if twins:
            assert _oanim.placed_images() == images, (label, (x, y), "images taken", _oanim.placed_images() - images)
        if off == on:
            continue
        differ = [i for i in range(0, len(off), 4) if off[i:i + 4] != on[i:i + 4]]
        far = [i for i in differ if max(abs(off[i + k] - on[i + k]) for k in range(4)) > 1]
        most = max(abs(off[i + k] - on[i + k]) for i in differ for k in range(4))
        worst.append((len(differ), len(far), most))
        assert len(far) <= edges, (label, (x, y), "pictures differ", len(differ), len(far), most,
                                   [(i // 4 % W, i // 4 // W, list(off[i:i + 4]), list(on[i:i + 4]))
                                    for i in far[:6]])
    if twins:
        shape_twins(twins, "SHAPE")
        for (x, y), on in zip(views, shown):
            twin = render(x, y, solid)
            differ = [i for i in range(0, len(on), 4) if on[i:i + 4] != twin[i:i + 4]]
            assert not differ, (label, (x, y), "not as its Shape Mask twin", len(differ),
                                [(i // 4 % W, i // 4 // W, list(twin[i:i + 4]), list(on[i:i + 4])) for i in differ[:6]])
        shape_twins(twins, "ALPHA")
    print("alpha masks stencil:", label, worst)


assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
assert _oanim.alpha_masks_stencil(True) >= 0
if _oanim.render_kept(64, 48, ZOOM, 0.0, 0.0) is None:
    print("alpha masks stencil: no OpenGL here, pictures skipped")
else:
    # --- A gradient (filling the camera frame) Alpha-masked by a solid circle, shown and hidden.
    for hidden in (False, True):
        assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
        circle("spot", -1.0, 0.5, 2.5, hidden=hidden)
        assert ops.layer.new_gradient(x1="-3", y1="-3", x2="3", y2="3") == {"FINISHED"}
        alpha_mask(layers.active, "spot")
        # The old way lays the circle's seam on twice (its right edge a little wider).
        compare("gradient masked by a solid circle" + (" (hidden)" if hidden else ""), 1, edges=48,
                twins=[layers.active])

    # --- The eye as a test rig's: a white with a solid line, an iris group Alpha-masked by the white, in it a gradient
    # Alpha-masked by a pupil. Both cards through the stencil, the group's and the gradient's.
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    square("white", -3.0, 3.0, -2.0, 2.0, color=(1.0, 1.0, 1.0, 1.0), line=((0.1, 0.05, 0.0, 1.0), 0.3))
    circle("pupil", 0.3, 0.0, 1.3, color=(0.0, 0.0, 0.0, 1.0), hidden=True)
    iris = new_group("iris")
    disc = circle("disc", 0.0, 0.0, 2.2, color=(0.2, 0.5, 0.9, 1.0))
    into(disc, iris)
    assert ops.layer.new_gradient(x1="-2", y1="-2", x2="2", y2="2") == {"FINISHED"}
    gradient = layers.active
    into(gradient, iris)
    alpha_mask(gradient, "pupil")
    alpha_mask(iris, "white")
    # The outermost pixels of the white's line, its soft edge, don't count in a Shape Mask's coverage: the iris stops a
    # pixel short there (two rows of 40 pixels, the disc reaching past the white's top and bottom).
    compare("eye", 2, edges=100, twins=[gradient, iris])
    # A line placed Inside over its own solid fill covers nothing the fill doesn't (a test rig's whites and pupils).
    layers.active = [l for l in layers.all() if l.name == "white"][0]
    layers.active.set_shape_style(0, line_align="INSIDE")
    # Two rows of the disc's 37 pixels at the white's top and two at its bottom, 3 levels apart: the picture multiplies the
    # two soft edges there, the stencil gives the disc's own colour.
    compare("eye, the white's line Inside", 2, edges=150, twins=[gradient, iris])

    # --- As a pupil may be built: the gradient Alpha-masked by a layer shown in the same group (the iris disc
    # itself, or a pupil drawn over it). The group is drawn whole (an Alpha Mask), its layers straight on the canvas
    # under its cut; the gradient's own mask was worked out as if nothing were held, letting the group's cut go, and
    # the layers drawn after it were cut only by the gradient's mask: the iris's top poked out above the white (2768
    # pixels here, 955 on a test rig at camera size).
    def outside_white(img, base, reach):
        """Pixels drawn differently from `base` (the iris group hidden) above or below the white's rows."""
        n = 0
        for py in range(H):
            if abs((py - H / 2) / ZOOM) <= reach:
                continue
            row = py * W * 4
            if img[row:row + W * 4] != base[row:row + W * 4]:
                n += sum(1 for i in range(row, row + W * 4, 4) if img[i:i + 4] != base[i:i + 4])
        return n

    for source, gradient_first in (("disc", False), ("disc", True), ("pupil", False)):
        assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
        square("white", -4.0, 4.0, -2.0, 2.0, color=(1.0, 1.0, 1.0, 1.0))
        iris = new_group("iris")
        disc = circle("disc", 0.0, 1.5, 2.5, color=(0.5, 0.3, 0.1, 1.0))
        assert ops.layer.new_gradient(x1="-3", y1="-3", x2="3", y2="3") == {"FINISHED"}
        gradient = layers.active
        gradient.name = "gradient"
        alpha_mask(iris, "white")
        inside = [gradient, disc] if gradient_first else [disc, gradient]
        if source == "pupil":
            inside.append(circle("pupil", 0.3, 1.8, 1.2, color=(0.0, 0.0, 0.0, 1.0)))
        alpha_mask(gradient, source)
        for l in inside:
            into(l, iris)
        for on in (False, True):
            _oanim.alpha_masks_stencil(on)
            img = render(0.0, 0.0)
            iris.visible = False
            base = render(0.0, 0.0)
            iris.visible = True
            leak = outside_white(img, base, 2.05)
            assert leak == 0, ("the iris drawn outside the white", source, "stencil" if on else "pictured", leak)
        compare("gradient masked by %s in the same group%s" % (source, ", moved in first" if gradient_first else ""), 2,
                edges=60, twins=[gradient, iris])

    # --- Steps: a circle Added, a square Subtracted, and Inverse; and two layers by Difference.
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    circle("a", -1.0, 0.0, 3.0, hidden=True)
    square("b", 0.0, 4.0, -1.0, 1.0, hidden=True)
    assert ops.layer.new_gradient(x1="-4", y1="0", x2="4", y2="0") == {"FINISHED"}
    g = layers.active
    alpha_mask(g, "a")
    layers.active = g
    assert ops.mask.add(card="0", sources="b", mode="SUBTRACT") == {"FINISHED"}
    compare("add then subtract", 1, twins=[g])
    assert ops.mask.set(index="0", step="1", invert="1") == {"FINISHED"}
    compare("subtract the outside", 1, twins=[g])

    # --- Soft masking layers stay pictured: a fill not fully opaque, a layer faded, a gradient.
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    circle("soft", 0.0, 0.0, 2.5, color=(1.0, 1.0, 1.0, 0.6), hidden=True)
    target = square("target", -4.0, 4.0, color=(0.9, 0.3, 0.1, 1.0))
    alpha_mask(target, "soft")
    compare("soft fill", 0)
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    faded = circle("faded", 0.0, 0.0, 2.5, hidden=True)
    faded.opacity = 0.5
    target = square("target", -4.0, 4.0, color=(0.9, 0.3, 0.1, 1.0))
    alpha_mask(target, "faded")
    compare("faded layer", 0)
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    assert ops.layer.new_gradient(x1="-3", y1="0", x2="3", y2="0") == {"FINISHED"}
    layers.active.name = "ramp"
    target = square("target", -4.0, 4.0, color=(0.9, 0.3, 0.1, 1.0))
    alpha_mask(target, "ramp")
    compare("gradient as the mask", 0)
    # A soft card and a hard one on one layer: the hard one through the stencil, the soft one pictured.
    circle("hard", 1.0, 0.0, 2.5, hidden=True)
    alpha_mask(target, "hard")
    compare("a soft card and a hard one", 1, edges=16)

    # --- A switch as the masking layer (cutters and mattes often come in so): its
    # drawings all solid, it goes through the stencil too, drawing only the one it shows, as the picture does (a Shape
    # Mask's coverage draws them all). Shown and hidden, either drawing picked.
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    assert ops.layer.new_gradient(x1="-3", y1="-3", x2="3", y2="3") == {"FINISHED"}
    gradient = layers.active
    assert ops.layer.new_switch() == {"FINISHED"}
    mouth = layers.active
    mouth.name = "mouth"
    # Both within the camera frame the gradient fills, each where the other isn't.
    for drawing in (circle("open", 0.0, 0.0, 0.8), square("shut", -1.7, 1.7, -0.15, 0.15, color=(1.0, 1.0, 1.0, 1.0))):
        into(drawing, mouth)
    assert sorted(c.name for c in mouth.children) == ["open", "shut"], [c.name for c in mouth.children]
    alpha_mask(gradient, "mouth")
    for shown, hidden in (("open", False), ("shut", False), ("open", True)):
        assert ops.layer.switch_set(layer="mouth", child=shown) == {"FINISHED"}
        mouth.visible = not hidden
        compare("a switch showing %s%s" % (shown, ", hidden" if hidden else ""), 1, edges=90)
        # Only the drawing it shows masks: the gradient where it is (x 1.2 the bar's alone, y 0.5 the circle's).
        img = render(0.0, 0.0)
        alpha = lambda x, y: img[(int(H / 2 + y * ZOOM) * W + int(W / 2 + x * ZOOM)) * 4 + 3]
        assert (alpha(1.2, 0.0) > 0, alpha(0.0, 0.5) > 0) == (shown == "shut", shown == "open"), (
            shown, alpha(1.2, 0.0), alpha(0.0, 0.5))

    # --- A white whose line is brushed (Soft Round), Inside over its fill, Alpha-masking the iris: Rendered (as every
    # render to a file) keeps the stamps' soft outer pixels, so the card is pictured, exactly as before; Solid takes the
    # stencil's edge, a Shape Mask's, for the speed (a test rig's irises: a ring a pixel or two wide, up to 130 levels).
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    white = square("white", -3.0, 3.0, -2.0, 2.0, color=(1.0, 1.0, 1.0, 1.0), line=((1.0, 1.0, 1.0, 1.0), 0.3),
                   align="INSIDE")
    assert ops.brush.preset_load(preset="Soft Round", library="1") == {"FINISHED"}
    assert white.shape_brush(0)["preset"] == "Soft Round", white.shape_brush(0)
    iris = new_group("iris")
    disc = circle("disc", 0.0, 1.0, 2.6, color=(0.5, 0.3, 0.1, 1.0))
    into(disc, iris)
    alpha_mask(iris, "white")
    for (x, y) in ((0.0, 0.0), (9.0, 6.0)):
        _oanim.alpha_masks_stencil(False)
        off = render(x, y)
        _oanim.alpha_masks_stencil(True)
        before = _oanim.alpha_masks_stencil()
        on = render(x, y)
        assert _oanim.alpha_masks_stencil() == before, ("Rendered: the brushed line's card pictured", (x, y))
        assert on == off, ("Rendered: the stamps' alpha as before", (x, y),
                           sum(1 for i in range(0, len(on), 4) if on[i:i + 4] != off[i:i + 4]))
        # (Cards are counted as they are worked out, kept until anything changes: the switch makes them anew.)
        _oanim.alpha_masks_stencil(False)
        render(x, y, True)
        _oanim.alpha_masks_stencil(True)
        before = _oanim.alpha_masks_stencil()
        solid = render(x, y, True)
        assert _oanim.alpha_masks_stencil() > before, ("Solid: the card through the stencil", (x, y))
        assert solid != on, ("Solid: the stencil's edge, not the stamps'", (x, y))
        # Viewports in both shadings, nothing changed between: each its own cards.
        assert render(x, y) == on, ("Rendered after Solid: the stamps' alpha still", (x, y))
        assert render(x, y, True) == solid, ("Solid after Rendered: the stencil's edge still", (x, y))
    compare("a brushed white, in Solid", 1, edges=250, twins=[iris], solid=True)
_oanim.alpha_masks_stencil(True)
print("alpha masks stencil ok")
