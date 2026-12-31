"""An Alpha Mask's areas by only part of a vector layer: Mask With (Drawn, Fills, Strokes), Fill Every Shape and Grow.

An Alpha Mask took each masking layer as it is drawn, whole. Now its areas have a Shape Mask's settings but for Line and
Extend: Fills end at the inner edge of the layer's lines (a Shape Mask's Line: Inside), Drawn covers the lines too. A
raster layer, a gradient and media count as drawn whatever is set, in a group too.

Of solid layers they go through the stencil, exactly a Shape Mask of the same settings; pictured (see-through ones, or
with the stencil off), the same but for the edges.

The pictures need GL: background runs only check the settings. Run it in a window (a private copy, over remote control):
    OpenAnimate --python tests/test_alpha_mask_parts.py
"""

import pathlib
import tempfile

import oanim
from oanim import _oanim

layers = oanim.data.layers
ops = oanim.ops
folder = pathlib.Path(tempfile.mkdtemp(prefix="oanim_alpha_parts_"))
W = H = 160
ZOOM = 20.0  # pixels a document unit: the view is 8 units across, centred on 0
BLACK = (0.0, 0.0, 0.0, 1.0)


def find(name):
    return next(l for l in layers.all() if l.name == name)


def square(name, x0, x1, hidden=False, color=(1.0, 0.0, 0.0, 1.0), opacity=1.0, line=None, fill=True, y0=None, y1=None):
    ops.layer.new()
    l = layers.active
    l.name = name
    assert l.add_primitive("BOX", [(x0, x0 if y0 is None else y0), (x1, x1 if y1 is None else y1)], fill=True)
    style = {"fill": color, "has_fill": fill}
    if line is None:
        style["has_outline"] = False
    else:
        style["line"], style["line_width"] = line
    l.set_shape_style(0, **style)
    l.visible = not hidden
    l.opacity = opacity
    return l


def scene(**by):
    """art (red, -3.5..3.5) on top of `by` (hidden, -2..2), to mask with."""
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    by.setdefault("line", (BLACK, 0.8))
    square("by", -2.0, 2.0, hidden=True, **by)
    layers.active = square("art", -3.5, 3.5)
    return layers.active


def step(layer, card=0):
    return layer.masks[card]["steps"][0]


# --- The settings -------------------------------------------------------------------------------------------------
art = scene()
assert ops.mask.add(sources="by", mode="ADD", kind="ALPHA", shape="FILLS_ONLY", grow="3") == {"FINISHED"}
assert (step(art)["shape"], step(art)["grow"]) == ("FILLS_ONLY", 3.0), step(art)
assert ops.mask.set(index=0, step=0, shape="STROKES_ONLY") == {"FINISHED"}
assert step(art)["shape"] == "STROKES_ONLY"
assert ops.mask.set(index=0, step=0, shape="AS_DRAWN", filled="1", grow="-2") == {"FINISHED"}
assert (step(art)["shape"], step(art)["filled"], step(art)["grow"]) == ("AS_DRAWN", True, -2.0), step(art)
# What only a Shape Mask has is refused still, nothing changed.
for name, value in (("line", "UNDER"), ("inside_stroke", "1"), ("extend", "UP"), ("cuts", "LINES"), ("end_lines", "1")):
    assert ops.mask.set(**{"index": 0, "step": 0, name: value}) == {"CANCELLED"}, name
assert (step(art)["shape"], step(art)["filled"], step(art)["grow"]) == ("AS_DRAWN", True, -2.0), step(art)

# Saved and read back.
path = folder / "parts.oanim"
assert ops.wm.save_as_mainfile(filepath=str(path)) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=str(path)) == {"FINISHED"}
art = find("art")
assert (step(art)["shape"], step(art)["filled"], step(art)["grow"]) == ("AS_DRAWN", True, -2.0), step(art)

# Convert To keeps them both ways, Fills ending inside the line in both.
layers.active = art
assert ops.mask.set(index=0, step=0, shape="FILLS_ONLY") == {"FINISHED"}
assert ops.mask.convert(index=0, kind="SHAPE") == {"FINISHED"}
assert (step(art)["shape"], step(art)["line"], step(art)["filled"], step(art)["grow"]) == (
    "FILLS_ONLY", "INSIDE", True, -2.0), step(art)
assert ops.mask.convert(index=0, kind="ALPHA") == {"FINISHED"}
assert (step(art)["shape"], step(art)["filled"], step(art)["grow"]) == ("FILLS_ONLY", True, -2.0), step(art)

# A group of areas' Grow goes into its layers, as a Shape Mask's.
art = scene()
assert ops.mask.add(empty="1", kind="ALPHA") == {"FINISHED"}
assert ops.mask.group(index=0, verb="ADD") == {"FINISHED"}
assert ops.mask.add(card=0, group=0, sources="by", mode="ADD") == {"FINISHED"}
assert ops.mask.set(index=0, step=0, grow="4") == {"FINISHED"}
assert step(art)["grow"] == 4.0, step(art)

# A click picks the masked layer only where its areas' parts are (without Grow, as in a Shape Mask).
for how, want in (({}, {0: 1, 2.0: 1, 2.8: 0}), ({"shape": "FILLS_ONLY"}, {0: 1, 2.0: 0}),
                  ({"shape": "STROKES_ONLY"}, {0: 0, 2.0: 1})):
    art = scene()
    assert ops.mask.add(sources="by", mode="ADD", kind="ALPHA", **how) == {"FINISHED"}
    for x, shown in want.items():
        layers.active = find("by")
        ops.layer.select_at(x=str(x), y="0")
        assert (layers.active.name == "art") == bool(shown), ("picked", how, x)


# --- Pixels (GL only) -----------------------------------------------------------------------------------------------
def picture(stencil=True, fresh=True, **how):
    _oanim.alpha_masks_stencil(stencil)
    pixels, _ = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=fresh, touch=fresh, **how)
    _oanim.alpha_masks_stencil(True)
    return pixels


def at(pixels, x, y):
    """How much shows at (x, y), 0 to 1."""
    return pixels[(int(H / 2 - y * ZOOM) * W + int(W / 2 + x * ZOOM)) * 4 + 3] / 255.0


def near(value, want, what):
    assert abs(value - want) < 0.03, (what, value, want)


def apart(a, b, by=1):
    """The pixels more than `by` levels apart."""
    return [i // 4 for i in range(0, len(a), 4) if max(abs(a[i + k] - b[i + k]) for k in range(4)) > by]


def across(pixels, want, what):
    """Shown along x (y 0): `want` {x: how much}."""
    for x, v in want.items():
        near(at(pixels, x, 0.0), v, (what, x))


if _oanim.render_kept(W, H, ZOOM, 0.0, 0.0) is None:
    print("alpha mask parts: pixel checks skipped (no GL in a background run)")
else:
    # `by` is filled to 2 with a line from 1.6 to 2.4; a pixel is 0.05.
    CASES = (
        ("drawn", {}, {0: 1, 1.5: 1, 2.0: 1, 2.3: 1, 2.5: 0}),
        ("fills", {"shape": "FILLS_ONLY"}, {0: 1, 1.5: 1, 1.7: 0, 2.0: 0, 2.3: 0}),
        ("strokes", {"shape": "STROKES_ONLY"}, {0: 0, 1.5: 0, 1.7: 1, 2.3: 1, 2.5: 0}),
        ("drawn, grown", {"grow": "6"}, {0: 1, 2.6: 1, 2.8: 0}),
        ("drawn, shrunk", {"grow": "-6"}, {0: 1, 2.0: 1, 2.2: 0}),
        ("fills, grown", {"shape": "FILLS_ONLY", "grow": "6"}, {0: 1, 1.8: 1, 2.0: 0, 2.3: 0}),
        ("fills, grown past the line", {"shape": "FILLS_ONLY", "grow": "20"}, {0: 1, 2.0: 1, 2.5: 1, 2.7: 0}),
        ("fills, shrunk", {"shape": "FILLS_ONLY", "grow": "-6"}, {0: 1, 1.2: 1, 1.4: 0, 2.0: 0}),
        ("strokes, grown", {"shape": "STROKES_ONLY", "grow": "6"}, {0: 0, 1.2: 0, 1.4: 1, 2.6: 1, 2.8: 0}),
        ("strokes, shrunk", {"shape": "STROKES_ONLY", "grow": "-4"}, {0: 0, 1.7: 0, 2.0: 1, 2.3: 0}),
    )
    for name, how, want in CASES:
        art = scene()
        assert ops.mask.add(sources="by", mode="ADD", kind="ALPHA", **how) == {"FINISHED"}
        before = _oanim.alpha_masks_stencil()
        on = picture()
        assert _oanim.alpha_masks_stencil() > before, (name, "through the stencil")
        across(on, want, (name, "stencil"))
        off = picture(stencil=False)
        across(off, want, (name, "pictured"))
        # The same but on the smoothed edges, which the two round differently at the corners.
        far = [i for i in apart(on, off, 70) if off[i * 4 + 3] in (0, 255)]
        assert not far, (name, "stencil and pictured", len(far), far[:8])
        # Exactly a Shape Mask of the same settings, but for Fills grown, which take the line's place there too.
        if not (how.get("shape") == "FILLS_ONLY" and float(how.get("grow", 0)) > 0):
            assert ops.mask.convert(index=0, kind="SHAPE") == {"FINISHED"}
            assert not apart(on, picture(), 0), (name, "not its Shape Mask")

    # A group of areas grown.
    art = scene()
    assert ops.mask.add(empty="1", kind="ALPHA", start="NOTHING") == {"FINISHED"}
    assert ops.mask.group(index=0, verb="ADD") == {"FINISHED"}
    assert ops.mask.add(card=0, group=0, sources="by", mode="ADD") == {"FINISHED"}
    assert ops.mask.set(index=0, step=0, grow="6") == {"FINISHED"}
    for stencil in (True, False):
        across(picture(stencil), {0: 1, 2.6: 1, 2.8: 0}, ("a group grown", stencil))

    # Inverse, and a second card of the same layer with other parts: each its own.
    art = scene()
    assert ops.mask.add(sources="by", mode="ADD", kind="ALPHA", shape="FILLS_ONLY", invert="1") == {"FINISHED"}
    for stencil in (True, False):
        across(picture(stencil), {0: 0, 1.5: 0, 1.7: 1, 3.0: 1}, ("fills, Inverse", stencil))
    assert ops.mask.add(sources="by", mode="ADD", kind="ALPHA") == {"FINISHED"}
    for stencil in (True, False):
        across(picture(stencil), {0: 0, 1.7: 1, 2.3: 1, 3.0: 0}, ("outside the fills, within what is drawn", stencil))

    # Only an outline: Fill Every Shape fills it, solid; Fills with it, up to the line.
    for shape, want in (("AS_DRAWN", {0: 1, 2.0: 1, 2.5: 0}), ("FILLS_ONLY", {0: 1, 1.5: 1, 2.0: 0})):
        art = scene(fill=False, color=(0.0, 0.0, 0.0, 0.2))
        assert ops.mask.add(sources="by", mode="ADD", kind="ALPHA", shape=shape, filled="1") == {"FINISHED"}
        for stencil in (True, False):
            across(picture(stencil), want, ("outline filled", shape, stencil))
    # A shape with neither a fill nor a line of its own: only its inside, by either kind. (It has no place of its own on the
    # image to go by.)
    for kind in ("ALPHA", "SHAPE"):
        art = scene(fill=False, line=None)
        assert ops.mask.add(sources="by", mode="ADD", kind=kind, filled="1") == {"FINISHED"}
        for stencil in (True, False):
            across(picture(stencil), {0: 1, 1.9: 1, 2.1: 0}, ("a bare shape filled", kind, stencil))

    # See-through: its fill's alpha everywhere it reaches, grown or not (the grown rim isn't laid over it twice).
    for name, how, want in (
        ("fills", {"shape": "FILLS_ONLY"}, {0: 0.5, 1.5: 0.5, 1.7: 0, 2.3: 0}),
        ("fills, grown", {"shape": "FILLS_ONLY", "grow": "6"}, {0: 0.5, 1.5: 0.5, 1.6: 0.5, 1.8: 0.5, 2.0: 0}),
        ("strokes", {"shape": "STROKES_ONLY"}, {0: 0, 1.7: 1, 2.3: 1}),
        ("drawn, shrunk", {"grow": "-12"}, {0: 0.5, 1.5: 0.5, 1.7: 1, 1.9: 0}),
    ):
        art = scene(color=(1.0, 1.0, 1.0, 0.5))
        assert ops.mask.add(sources="by", mode="ADD", kind="ALPHA", **how) == {"FINISHED"}
        across(picture(), want, ("see-through", name))
    art = scene(color=(1.0, 1.0, 1.0, 0.5), line=None)
    assert ops.mask.add(sources="by", mode="ADD", kind="ALPHA", grow="6") == {"FINISHED"}
    across(picture(), {0: 0.5, 1.8: 0.5, 1.95: 0.5, 2.05: 0.5, 2.2: 0.5, 2.4: 0}, "see-through, no line, grown")

    # A faded layer, and one in a faded group with a raster layer: the raster as drawn, the square its fill alone.
    art = scene(opacity=0.5)
    assert ops.mask.add(sources="by", mode="ADD", kind="ALPHA", grow="6") == {"FINISHED"}
    across(picture(), {0: 0.5, 2.0: 0.5, 2.6: 0.5, 2.8: 0}, "faded, grown")
    assert ops.mask.set(index=0, step=0, grow="0", shape="FILLS_ONLY") == {"FINISHED"}
    across(picture(), {0: 0.5, 1.5: 0.5, 1.7: 0, 2.3: 0}, "faded, fills")
    for opacity in (1.0, 0.5):
        art = scene()
        ops.layer.new_raster()
        paint = layers.active
        paint.name = "paint"
        assert ops.layer.new_group() == {"FINISHED"}
        group = layers.active
        group.name = "both"
        for l in (paint, find("by")):
            l.visible = True
            layers.active = l
            assert ops.layer.move_to_group(group=str(group.id)) == {"FINISHED"}
        # (Raster pixels as the document's: from its 2.8 out to the right.)
        pixel = 2.0 / oanim.data.document.height
        _oanim.layer_raster_fill(paint._id, int(2.8 / pixel), -400, int(3.2 / pixel), 400, 1.0, 1.0, 1.0, 1.0)
        group.opacity = opacity
        group.visible = False
        layers.active = art
        assert ops.mask.add(sources="both", mode="ADD", kind="ALPHA", shape="FILLS_ONLY") == {"FINISHED"}
        across(picture(), {0: opacity, 1.5: opacity, 1.7: 0, 2.3: 0, 3.0: opacity}, ("in a group with paint", opacity))
        assert ops.mask.set(index=0, step=0, shape="STROKES_ONLY") == {"FINISHED"}
        across(picture(), {0: 0, 1.7: opacity, 2.3: opacity, 3.0: opacity}, ("lines and paint", opacity))

    # The masking layer under an Alpha Mask of its own, by a layer taken whole: each its own parts.
    art = scene()
    square("half", -4.0, 0.5, hidden=True, line=(BLACK, 0.4))
    layers.active = find("by")
    assert ops.mask.add(sources="half", mode="ADD", kind="ALPHA") == {"FINISHED"}
    layers.active = art
    assert ops.mask.add(sources="by", mode="ADD", kind="ALPHA", shape="FILLS_ONLY") == {"FINISHED"}
    for stencil in (True, False):
        across(picture(stencil), {-1.5: 1, -1.7: 0, 0: 1, 0.6: 1, 0.8: 0, 1.5: 0}, ("its own mask", stencil))

    # A brushed line, soft: Strokes has its stamps' alpha, Fills none of it.
    art = scene()
    by = layers.active = find("by")
    assert ops.brush.preset_load(preset="Soft Round", library="1") == {"FINISHED"}
    assert by.shape_brush(0)["preset"] == "Soft Round", by.shape_brush(0)
    layers.active = art
    assert ops.mask.add(sources="by", mode="ADD", kind="ALPHA", shape="FILLS_ONLY") == {"FINISHED"}
    across(picture(), {0: 1, 1.4: 1, 2.0: 0, 2.3: 0}, "brushed, fills")
    assert ops.mask.set(index=0, step=0, shape="STROKES_ONLY") == {"FINISHED"}
    strokes = picture()
    across(strokes, {0: 0, 1.2: 0, 2.0: 1, 2.8: 0}, "brushed, strokes")
    assert any(0.1 < at(strokes, 1.6 + 0.05 * i, 0.0) < 0.9 for i in range(17)), "its stamps' soft edges"

    # Changed while the viewport keeps its image: drawn again as if from nothing. The masking layer shown, too.
    for shown in (False, True):
        art = scene(color=(1.0, 1.0, 1.0, 0.5))
        find("by").visible = shown
        layers.active = art
        assert ops.mask.add(sources="by", mode="ADD", kind="ALPHA") == {"FINISHED"}
        picture()
        for how in ({"shape": "FILLS_ONLY"}, {"grow": "8"}, {"shape": "STROKES_ONLY"}, {"grow": "-3"},
                    {"shape": "AS_DRAWN"}, {"filled": "1"}, {"grow": "0"}):
            assert ops.mask.set(index=0, step=0, **how) == {"FINISHED"}
            kept = picture(fresh=False)
            assert not apart(kept, picture(), 1), ("kept", shown, how)
        find("by").set_point(0, (-1.0, -1.0))
        kept = picture(fresh=False)
        assert not apart(kept, picture(), 1), ("kept, the masking layer changed", shown)
print("alpha mask parts ok")
