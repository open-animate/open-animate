"""A layer cut away by one drawn over it (a mask's Subtract, or Add of its outside) has no rim along the cut.

Both edges are smoothed over the same pixels, so what is under the two showed between them, a thin line of the background
between an eyebrow and the eye it hides the top of. Such a cut ends a pixel and a half further in, under the layer over it.
Only where that layer hides it: not one hidden, see-through, under the layer it cuts, or whose area has a Grow of its own.

The pictures need GL: run it in a window (a private copy, over remote control):
    OpenAnimate --python tests/test_cut_tucked_under.py
"""

import oanim
from oanim import _oanim

layers = oanim.data.layers
ops = oanim.ops
W = H = 120
ZOOM = 20.0


def find(name):
    return next(l for l in layers.all() if l.name == name)


def box(name, a, b, color, line=None, fill=True):
    ops.layer.new()
    l = layers.active
    l.name = name
    assert l.add_primitive("BOX", [a, b], fill=True)
    style = {"fill": color, "has_fill": fill, "has_outline": line is not None}
    if line is not None:
        style["line"], style["line_width"] = line
    l.set_shape_style(0, **style)
    return l


BLUE, BLACK, BROWN = (0.0, 0.0, 1.0, 1.0), (0.0, 0.0, 0.0, 1.0), (0.2, 0.1, 0.05, 1.0)


def scene(line=(BROWN, 0.6), fill=False, color=BROWN, brow_on_top=True, group=False):
    """A blue page, a black eye on it and a brow over the eye's top, its edges off the pixels (.013)."""
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    make = [lambda: box("eye", (-2.0, -2.0), (2.0, 1.0), BLACK),
            lambda: box("brow", (-2.5, 0.013), (2.5, 2.013), color, line, fill)]
    box("page", (-4.0, -4.0), (4.0, 4.0), BLUE)
    for m in make if brow_on_top else reversed(make):
        m()
    eye = find("eye")
    if group:
        layers.active = eye
        assert ops.layer.group() == {"FINISHED"}
        eye = layers.active
        eye.name = "eyes"
    layers.active = eye
    return eye


def cut(**how):
    how = {"kind": "ALPHA", "mode": "SUBTRACT", **how}
    assert ops.mask.add(sources="brow", **how) == {"FINISHED"}


# (touch: the document told as changed, as the app does after a script or a click.)
def picture(stencil=True, solid=False, fresh=True, final=False):
    _oanim.alpha_masks_stencil(stencil)
    pixels, _ = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=fresh, touch=True, solid=solid, final=final)
    _oanim.alpha_masks_stencil(True)
    return pixels


def rim(pixels, x0=-1.5, x1=1.5):
    """The most blue across the brow's lower edge, where only the brow and the eye are."""
    most = 0
    for py in range(int(H / 2 + 0.05 * ZOOM), int(H / 2 + 1.2 * ZOOM)):
        for px in range(int(W / 2 + x0 * ZOOM), int(W / 2 + x1 * ZOOM)):
            most = max(most, pixels[(py * W + px) * 4 + 2])
    return most


def blue_at(pixels, x, y):
    return pixels[(int(H / 2 - y * ZOOM) * W + int(W / 2 + x * ZOOM)) * 4 + 2]


if _oanim.render_kept(W, H, ZOOM, 0.0, 0.0) is None:
    print("cut tucked under: pixel checks skipped (no GL in a background run)")
else:
    OWN = 20  # the brow's own blue is 13 of 255

    # An outline cutting with Fill Every Shape, as an eyebrow, by either kind of mask, in the stencil and pictured, one
    # layer or a group; a filled brow; an Add of the brow's outside.
    for name, make, how in (
        ("outline", {}, {"filled": "1"}),
        ("its line alone", {}, {}),
        ("a group", {"group": True}, {"filled": "1"}),
        ("a filled brow", {"fill": True}, {}),
        ("a fill with no line", {"fill": True, "line": None}, {}),
        ("strokes", {"fill": True}, {"shape": "STROKES_ONLY"}),
        ("the outside added", {}, {"filled": "1", "mode": "ADD", "invert": "1"}),
    ):
        for kind in ("ALPHA", "SHAPE"):
            eye = scene(**make)
            cut(kind=kind, **how)
            for look in ({}, {"stencil": False}, {"solid": True}, {"final": True}):
                pixels = picture(**look)
                assert rim(pixels) <= OWN, (name, kind, look, rim(pixels))
            # (With a Grow of its own it ends there: the rim this is about.)
            if name == "outline" and kind == "ALPHA":
                assert ops.mask.set(index=0, step=0, grow="0.0001") == {"FINISHED"}
                assert rim(picture(stencil=False)) > 2 * OWN, "a rim to take away"
                assert ops.mask.set(index=0, step=0, grow="0") == {"FINISHED"}
            # Its Grow as set, 0; and the eye still cut away above the brow's line.
            assert eye.masks[0]["steps"][0]["grow"] == 0.0
            if "filled" in how:
                assert blue_at(pixels, 0.0, 0.7) > 240, (name, kind, "cut away inside the brow")

    # Where the layer over it doesn't hide the cut, it ends where it did: the same picture as with a hair of Grow, which
    # turns the tuck off.
    def same_as_untucked(what):
        eye = layers.active
        now = picture()
        assert ops.mask.set(index=0, step=0, grow="0.0001") == {"FINISHED"}
        there = picture()
        assert ops.mask.set(index=0, step=0, grow="0") == {"FINISHED"}
        far = max(abs(a - b) for a, b in zip(now, there))
        assert far <= 70, (what, far)  # (a sample along the edge at most: a tuck changes whole pixels, 255)

    for kind in ("ALPHA", "SHAPE"):
        scene()
        cut(kind=kind, filled="1")
        find("brow").visible = False
        same_as_untucked("hidden")
        find("brow").visible = True
        find("brow").opacity = 0.5
        same_as_untucked("faded")
        scene(fill=True, line=None, color=(0.2, 0.1, 0.05, 0.5))
        cut(kind=kind)
        same_as_untucked("a see-through fill")
        # (Yellow, far from the eye's black.)
        scene(line=((1.0, 0.9, 0.1, 1.0), 0.6), color=(1.0, 0.9, 0.1, 1.0), brow_on_top=False)
        cut(kind=kind, filled="1")
        same_as_untucked("under the eye")
        scene(line=None)
        cut(kind=kind, filled="1")
        same_as_untucked("nothing drawn along the edge")
        scene(fill=True)
        cut(kind=kind, shape="FILLS_ONLY")
        same_as_untucked("fills, inside the line")
        # Not a cut: the eye shown in the brow alone.
        scene(fill=True)
        cut(kind=kind, mode="ADD")
        same_as_untucked("an Add")

        # A viewport's kept picture follows the brow's eye.
        scene()
        cut(kind=kind, filled="1")
        picture(fresh=False)
        for shown in (False, True):
            find("brow").visible = shown
            kept = picture(fresh=False)
            far = max(abs(a - b) for a, b in zip(kept, picture()))
            assert far <= 1, ("kept", kind, shown, far)
            assert (rim(kept) <= OWN) == shown, ("kept, its cut", kind, shown)
print("cut tucked under ok")
