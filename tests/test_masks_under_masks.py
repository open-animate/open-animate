"""An Alpha Mask uses its masking layers as they render: one with masks of its own masks through them (it lent its whole shape),
in Solid and Rendered alike, Shape or Alpha Masks, through several, and round a loop. Its own Clip to Below is how it shows, not
what it masks with.

The pictures need GL. Run it in a window (a private copy, over remote control):
    OpenAnimate --python tests/test_masks_under_masks.py
"""
import oanim
from oanim import _oanim

ops, layers = oanim.ops, oanim.data.layers
W, H, ZOOM = 800, 600, 40.0
BLUE = (0.0, 0.0, 1.0, 1.0)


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


def render(solid):
    """The picture, and the images it took."""
    n = _oanim.placed_images()
    return _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, solid=solid)[0], _oanim.placed_images() - n


def at(picture, x, y):
    i = ((H // 2 - 1 - int(y * ZOOM)) * W + W // 2 + int(x * ZOOM)) * 4
    return picture[i:i + 4]


def off_by(a, b, least):
    return sum(1 for i in range(0, len(a), 4) if max(abs(a[i + k] - b[i + k]) for k in range(4)) >= least)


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
            for solid in (True, False):
                now = render(solid)[0]
                # In the cutter but outside its own mask it doesn't mask: as beyond the cutter.
                assert at(now, 2.2, 0.0) == at(now, 4.0, 0.0) != at(now, 0.0, 0.0), (what, solid, "its own mask counts")
    # Through two, with a Clip to Below, and in a loop (each masked by the other: drawn once round).
    for kind in ("SHAPE", "ALPHA"):
        assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
        shape("BOX", "last", -1.0, -4.0, 1.0, 4.0, WHITE, hidden=True)
        second = shape("BOX", "second", -4.0, -1.0, 4.0, 1.0, WHITE, hidden=True)
        first = shape("CIRCLE", "first", -3.0, -3.0, 3.0, 3.0, WHITE, hidden=True)
        target = shape("BOX", "target", -5.0, -4.0, 5.0, 4.0, (0.9, 0.4, 0.1, 1.0))
        mask(second, "last", "ADD", kind=kind)
        mask(first, "second", "ADD", kind="ALPHA")
        mask(target, "first", "ADD")
        for solid in (True, False):
            now = render(solid)[0]
            shows = [at(now, x, y)[3] > 0 for x, y in ((0.0, 0.0), (2.0, 0.0), (0.0, 2.0))]
            assert shows == [True, False, False], (kind, solid, shows)
    for solid in (True, False):
        assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
        base = shape("BOX", "base", -1.0, -1.0, 1.0, 1.0, WHITE)
        cutter = shape("CIRCLE", "cutter", -3.0, -3.0, 3.0, 3.0, WHITE)
        cutter.clip_to_below = True
        target = shape("BOX", "target", -5.0, -4.0, 5.0, 4.0, (0.9, 0.4, 0.1, 1.0))
        mask(target, "cutter", "ADD")
        now, top = render(solid)[0], (0.9 * 255, 0.4 * 255, 0.1 * 255)
        assert abs(at(now, 0.0, 0.0)[1] - top[1]) < 2 and at(now, 2.0, 0.0) == at(now, 0.0, 0.0), (solid, "its clip left out")
        assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
        one = shape("BOX", "one", -3.0, -1.0, 3.0, 1.0, WHITE)
        two = shape("BOX", "two", -1.0, -3.0, 1.0, 3.0, WHITE)
        mask(one, "two", "ADD")
        mask(two, "one", "ADD")
        now = render(solid)[0]
        assert at(now, 0.0, 0.0)[3] == 255 and at(now, 2.0, 0.0)[3] == at(now, 0.0, 2.0)[3] == 0, (solid, "a loop")
    # An Alpha Mask from Hide All with every area shut masks nothing, as a Shape Mask does: its layer went altogether. One whose
    # only area's layer is hidden, with Masks While Hidden off, hides it, as a clip to a hidden layer does.
    for kind in ("SHAPE", "ALPHA"):
        for change in ({"muted": "1"}, {"hidden_masks": "0"}):
            for solid in (False, True):
                assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
                shape("BOX", "cutter", -1.0, -1.0, 1.0, 1.0, WHITE, hidden=True)
                target = shape("BOX", "target", -5.0, -4.0, 5.0, 4.0, (0.9, 0.4, 0.1, 1.0))
                bare = render(solid)[0]
                mask(target, "cutter", "ADD", kind=kind)
                assert target.masks[0]["start"] == "NOTHING"
                assert at(render(solid)[0], 3.0, 0.0) != at(bare, 3.0, 0.0), "masked"
                assert ops.mask.set(index="0", step="0", **change) == {"FINISHED"}
                now = render(solid)[0]
                if kind == "ALPHA" and "hidden_masks" in change:
                    assert at(now, 0.0, 0.0) == at(now, 3.0, 0.0) != at(bare, 0.0, 0.0), (solid, "hidden with what masks it")
                else:
                    assert now == bare, (kind, change, solid, "nothing left to mask by")
    # A group as an Alpha Mask is what the group shows: a layer in it held by a soft Alpha Mask of its own, too.
    for soft in (1.0, 0.5):
        for solid in (False, True):
            assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
            hole = shape("BOX", "hole", -1.0, -1.0, 1.0, 1.0, WHITE)
            hole.opacity = soft
            held = shape("BOX", "held", -4.0, -3.0, 4.0, 3.0, WHITE)
            mask(held, "hole", "ADD")
            hole.visible = False
            assert ops.layer.group() == {"FINISHED"}
            layers.active.name = "both"
            target = shape("BOX", "target", -6.0, -5.0, 6.0, 5.0, (0.9, 0.4, 0.1, 1.0))
            mask(target, "both", "ADD")
            layers.active = target
            next(l for l in layers.all() if l.name == "both").visible = False
            now = render(solid)[0]
            assert at(now, 0.0, 0.0)[3] > 100 and at(now, 2.5, 0.0)[3] == 0, (soft, solid, at(now, 0.0, 0.0), at(now, 2.5, 0.0))
    # Masks While Hidden off on a group: a layer in it hidden goes from the mask alone, and the others stay inside what holds them.
    for held_by in ("clip", "SHAPE", "ALPHA"):
        for solid in (False, True):
            assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
            base = shape("BOX", "base", -1.0, -1.0, 1.0, 1.0, WHITE)
            shade = shape("BOX", "shade", -4.0, -3.0, 4.0, 3.0, WHITE)
            if held_by == "clip":
                shade.clip_to_below = True
            else:
                mask(shade, "base", "ADD", kind=held_by)
            spare = shape("BOX", "spare", 5.0, 4.0, 6.0, 5.0, WHITE)
            for l in layers.all():
                l.select = l.name in ("base", "shade", "spare")
            assert ops.layer.group() == {"FINISHED"}
            layers.active.name = "all"
            target = shape("BOX", "target", -7.0, -5.5, 7.0, 5.5, (0.9, 0.4, 0.1, 1.0))
            mask(target, "all", "ADD")
            assert ops.mask.set(index="0", step="0", hidden_masks="0") == {"FINISHED"}
            both = render(solid)[0]
            next(l for l in layers.all() if l.name == "spare").visible = False
            now = render(solid)[0]
            what = (held_by, solid)
            assert at(both, 5.5, 4.5) != at(now, 5.5, 4.5), (what, "the hidden one's own part goes")
            assert at(both, 0.0, 0.0) == at(now, 0.0, 0.0) and at(both, 2.5, 0.0) == at(now, 2.5, 0.0), (what, "the rest stays")
    # That is for what is in the group: what a layer in it is held inside, hidden and see-through, still holds it as it shows.
    for mode in ("ADD", "SUBTRACT"):
        for solid in (False, True):
            assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
            soft = shape("BOX", "soft", -1.5, -2.0, 1.5, 2.0, BLUE)
            soft.opacity = .5
            held = shape("BOX", "held", -4.0, -1.0, 4.0, 1.0, BLUE)
            mask(held, "soft", mode)
            soft.visible = False
            for l in layers.all():
                l.select = l.name in ("soft", "held")
            assert ops.layer.group() == {"FINISHED"}
            layers.active.name = "all"
            alone = at(render(solid)[0], 0.0, 0.0)[3]
            target = shape("BOX", "target", -7.0, -5.5, 7.0, 5.5, (1.0, 0.0, 0.0, 1.0))
            mask(target, "all", "ADD")
            assert ops.mask.set(index="0", step="0", hidden_masks="0") == {"FINISHED"}
            next(l for l in layers.all() if l.name == "all").visible = True
            now = render(solid)[0]
            assert 100 < alone < 150 and abs(at(now, 0.0, 0.0)[0] - alone) < 6, (mode, solid, alone, at(now, 0.0, 0.0))
    # And after one such mask is drawn, a layer hidden in another group of it is still left out.
    for solid in (False, True):
        assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}

        def grouped(names, name):
            for l in layers.all():
                l.select = l.name in names
            assert ops.layer.group() == {"FINISHED"}
            layers.active.name = name
            return layers.active

        shape("BOX", "a", -1.5, -2.0, 1.5, 2.0, BLUE)
        shape("BOX", "b", -5.0, -3.0, -4.0, -2.5, BLUE)
        grouped(("a", "b"), "O").opacity = .5
        next(l for l in layers.all() if l.name == "b").visible = False
        held = shape("BOX", "held", -4.0, -1.0, 3.0, 1.0, BLUE)
        mask(held, "O", "ADD")
        assert ops.mask.set(index="0", step="0", hidden_masks="0") == {"FINISHED"}
        shape("BOX", "on", 4.0, -3.0, 5.0, -2.0, BLUE)
        shape("BOX", "off", 3.5, 1.5, 5.0, 3.0, BLUE)
        grouped(("on", "off"), "N").opacity = .9
        grouped(("held", "N"), "all")
        next(l for l in layers.all() if l.name == "off").visible = False
        target = shape("BOX", "target", -7.0, -5.5, 7.0, 5.5, (1.0, 0.0, 0.0, 1.0))
        mask(target, "all", "ADD")
        assert ops.mask.set(index="0", step="0", hidden_masks="0") == {"FINISHED"}
        now = render(solid)[0]
        assert at(now, 4.2, 2.2)[3] == 0 and at(now, 4.5, -2.5)[3] > 200, (solid, at(now, 4.2, 2.2), at(now, 4.5, -2.5))
    # A masking group hidden by its own eye masks as it looks shown: a layer in it held by an area that leaves hidden ones out too.
    for kind in ("SHAPE", "ALPHA"):
        for solid in (False, True):
            assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
            shape("BOX", "base", -1.0, -2.0, 1.0, 2.0, BLUE)
            shade = shape("BOX", "shade", -4.0, -1.0, 4.0, 1.0, BLUE)
            mask(shade, "base", "ADD", kind=kind)
            assert ops.mask.set(index="0", step="0", hidden_masks="0") == {"FINISHED"}
            group = [l for l in layers.all()]
            for l in group:
                l.select = l.name in ("base", "shade")
            assert ops.layer.group() == {"FINISHED"}
            layers.active.name = "all"
            target = shape("BOX", "target", -7.0, -5.5, 7.0, 5.5, (1.0, 0.0, 0.0, 1.0))
            mask(target, "all", "ADD")
            looks = []
            next(l for l in layers.all() if l.name == "base").opacity = .4
            for eye in (True, False):
                next(l for l in layers.all() if l.name == "all").visible = eye
                now = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, solid=solid, touch=True)[0]
                looks.append([at(now, x, 0.0)[0] for x in (0.0, 3.0)])
            assert looks[0] == looks[1] and looks[0][0] > 40 > looks[0][1], (kind, solid, looks)
    # And so does what masks in there through a group of its own: that group shows, the one round it is the hidden one.
    for kind in ("SHAPE", "ALPHA"):
        for solid in (False, True):
            assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}

            def grouped(names, name):
                for l in layers.all():
                    l.select = l.name in names
                assert ops.layer.group() == {"FINISHED"}
                layers.active.name = name

            shape("BOX", "cut", -3.0, -2.0, 0.0, 2.0, BLUE).opacity = .5
            shade = shape("BOX", "shade", -4.0, -1.5, 4.0, 1.5, BLUE)
            mask(shade, "cut", "SUBTRACT")
            assert ops.mask.set(index="0", step="0", hidden_masks="0") == {"FINISHED"}
            shape("BOX", "small", 5.0, 4.0, 5.5, 4.5, BLUE)
            grouped(("shade", "small"), "inner")
            held = shape("BOX", "held", -4.0, -1.0, 4.0, 1.0, BLUE)
            mask(held, "inner", "ADD")
            grouped(("cut", "inner", "held"), "all")
            target = shape("BOX", "target", -7.0, -5.5, 7.0, 5.5, (1.0, 0.0, 0.0, 1.0))
            mask(target, "all", "ADD", kind=kind)
            looks = []
            for eye in (True, False):
                next(l for l in layers.all() if l.name == "all").visible = eye
                now = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, solid=solid, touch=True)[0]
                looks.append([at(now, x, 0.0)[0] for x in (-1.5, 2.0)])
            assert looks[0] == looks[1] and looks[0][1] > 200, (kind, solid, looks)
    # A hidden, see-through layer holding one in a masking group: the area it lends is there, though the group's own picture leaves it out.
    for within in (True, False):
        for solid in (False, True):
            assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}

            def grouped(names, name):
                for l in layers.all():
                    l.select = l.name in names
                assert ops.layer.group() == {"FINISHED"}
                layers.active.name = name

            shape("BOX", "hole", -2.0, -2.0, 2.0, 2.0, BLUE).opacity = .7
            grouped(("hole",), "holes")
            sleeve = shape("BOX", "sleeve", -5.0, -1.0, 5.0, 1.0, BLUE)
            mask(sleeve, "holes", "ADD")
            assert ops.mask.set(index="0", step="0", hidden_masks="1") == {"FINISHED"}
            grouped(("holes", "sleeve"), "all")
            next(l for l in layers.all() if l.name == ("hole" if within else "holes")).visible = False
            target = shape("BOX", "target", -7.0, -5.5, 7.0, 5.5, (1.0, 0.0, 0.0, 1.0))
            mask(target, "all", "ADD")
            assert ops.mask.set(index="0", step="0", hidden_masks="0") == {"FINISHED"}
            now = render(solid)[0]
            assert at(now, 0.0, 0.0)[0] > 100 and at(now, 4.0, 0.0)[3] == at(now, 0.0, 1.5)[3] == 0, (
                within, solid, at(now, 0.0, 0.0), at(now, 4.0, 0.0), at(now, 0.0, 1.5))
print("masks under masks ok")
