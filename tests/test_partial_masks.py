"""What a viewport draws again after a change (only where something changed, over the picture it had) where masks are in
it: a mask lends its shape before any masks of its own, and a hidden or faded away one lends it still, so a layer moved
under it shows in its new place; a gradient's old place is drawn again when its mask moves; and layers masking each
other round in a loop all count as changed when one of them moves. Each picture kept is held to one drawn afresh. And a
Shape Mask holds right after an image is cleared: a layer masked away shows nothing, in the viewport and in a render. A
drawing taken out of a mask's area, or deleted, and put back shows again.

Background runs have no GL: there this only says it was skipped. Run it in a window (a private copy, over remote
control) for the real check:
    OpenAnimate --python tests/test_partial_masks.py   (or run_python over remote control)
"""

import oanim
from oanim import _oanim

ops, L = oanim.ops, oanim.data.layers
W, H, ZOOM = 640, 360, 180.0


def scene():
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0


def box(name, x0, y0, x1, y1, color):
    assert ops.layer.new() == {"FINISHED"}
    layer = L.active
    layer.name = name
    layer.add_primitive("BOX", [(x0, y0), (x1, y1)], fill=True)
    layer.set_shape_style(layer.shape_count - 1, fill=color, has_outline=False)
    return layer


def mask(layer, by, kind, **kw):
    L.active = layer
    assert ops.mask.add(sources=by, kind=kind, **dict({"mode": "ADD"}, **kw)) == {"FINISHED"}, (layer.name, by, kind)


def kept(solid):
    return _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, renderer=60 + solid, touch=True, solid=solid)


def moved(what, change, most=None):
    """The picture after `change`, kept against fresh; the pixels it drew again."""
    for solid in (False, True):
        kept(solid)
        kept(solid)
    change()
    for solid in (False, True):
        got, box_drawn = kept(solid)
        truth, _ = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, solid=solid)
        off = sum(1 for i in range(0, len(got), 4) if any(abs(got[i + c] - truth[i + c]) > 2 for c in range(4)))
        assert off == 0, (what, "solid" if solid else "rendered", off, "pixels not drawn again; drawn", box_drawn)
        assert any(truth[3::4]), (what, "nothing shows")
        if most is not None:
            assert box_drawn, (what, "drew everything again")
            area = (box_drawn[2] - box_drawn[0]) * (box_drawn[3] - box_drawn[1])
            assert area <= most * W * H, (what, "drew", box_drawn)
    print(what, "ok")


def masked_by_group(kind, how):
    scene()
    shape = box("Shape", -0.4, -0.4, 0.2, 0.2, (1, 0, 0, 1))
    L.active = shape
    assert ops.layer.group() == {"FINISHED"}
    shape.parent.name = "Group"
    box("Far", 1.2, 0.7, 1.4, 0.9, (0, 1, 0, 1))
    art = box("Art", -1.6, -0.8, -0.5, 0.8, (0, 0, 1, 1))
    mask(art, "Group", kind)
    if how == "hidden":
        shape.visible = False
    elif how == "faded away":
        shape.opacity = 0.0
    elif how == "masked itself":
        mask(shape, "Far", "SHAPE")

    def go():
        art.location_x += 0.9
    moved("a layer moved under a %s mask, its shape %s" % (kind, how), go)


def gradient(kind, change):
    scene()
    assert ops.layer.new_gradient(x1="-1", y1="0", x2="1", y2="0", color1="#1a3d8f", color2="#ffd27a") == {"FINISHED"}
    g = L.active
    hole = box("Hole", -0.2, -0.2, 0.1, 0.1, (1, 0, 0, 1))
    hole.visible = False
    if change == "moved":
        mask(g, "Hole", kind)

        def go():
            hole.location_x += 0.35
        # (Only where the hole was and is: an eye's gradient doesn't redraw the view.)
        moved("a gradient's %s mask moved" % kind, go, most=0.25)
    else:
        moved("a gradient given a %s mask" % kind, lambda: mask(g, "Hole", kind))


def loop():
    scene()
    one = box("One", -0.8, -0.5, 0.3, 0.5, (1, 0, 0, 1))
    two = box("Two", -0.2, -0.3, 0.9, 0.7, (0, 0, 1, 1))
    user = box("User", -1.0, -0.8, 1.0, 0.8, (0, 1, 0, 0.5))
    mask(one, "Two", "SHAPE", mode="SUBTRACT")
    mask(two, "One", "SHAPE", mode="SUBTRACT")
    mask(user, "One", "SHAPE")

    def go():
        one.location_x += 0.3
    moved("two layers masking each other, one moved", go)

    def go_two():
        two.location_y -= 0.3
    moved("two layers masking each other, the other moved", go_two)


def loop_and_other():
    """A layer in no loop, worked out among those of two loops one in the other: a loop's layer still counts as changed."""
    scene()
    first = box("First", -1.0, -0.9, -0.7, -0.6, (1, 0, 0, 1))
    plain = box("Plain", 0.6, 0.6, 0.9, 0.9, (0, 0, 1, 1))
    plain.opacity = 0.0
    deep = box("Deep", -0.6, -0.4, -0.2, 0.2, (0, 1, 0, 1))
    outer = box("Outer", 0.5, -0.9, 0.9, -0.6, (0, 1, 1, 1))
    middle = box("Middle", -1.0, 0.7, -0.8, 0.9, (1, 1, 0, 1))
    middle.opacity = 0.0
    mask(first, "Outer|Plain", "ALPHA")
    mask(outer, "Middle", "ALPHA", mode="SUBTRACT")
    mask(middle, "Deep", "ALPHA", mode="SUBTRACT")
    mask(middle, "First", "ALPHA", mode="SUBTRACT")
    mask(deep, "Middle", "ALPHA", mode="SUBTRACT")

    def go():
        deep.location_x += 0.4
    moved("a layer deep in two loops of masks moved", go)


def loop_hidden():
    """A hidden layer in a loop of masks moved: the other one in the loop, worked out while the hidden one is (for a layer
    under it that the hidden one masks too), counts as changed as well."""
    scene()
    left = box("Left", -1.2, -0.6, -0.6, 0.6, (1, 0, 0, 1))
    right = box("Right", 0.4, -0.6, 1.2, 0.6, (0, 0, 1, 1))
    cut = box("Cut", -1.0, -0.3, 1.0, 0.3, (0, 1, 0, 1))
    mask(left, "Cut", "ALPHA")
    mask(right, "Cut", "ALPHA")
    mask(cut, "Right", "ALPHA", mode="SUBTRACT")
    cut.visible = False

    def go():
        cut.location_y += 0.25
    moved("a hidden layer in a loop of masks moved", go)


def blended_in_group():
    """A Multiply layer in a masked group drawn straight on the picture: never part of an image kept of still layers, which
    has nothing under it to multiply."""
    for kind in ("ALPHA", "SHAPE"):
        scene()
        box("Back", -1.2, -0.9, 1.2, 0.9, (0.9, 0.7, 0.4, 1))
        cut = box("Cut", -1.0, -0.8, -0.8, -0.6, (1, 0, 0, 1))
        box("Multiplied", -0.6, -0.5, 0.6, 0.5, (0.8, 0.2, 0.3, 1)).blend_mode = "MULTIPLY"
        assert ops.layer.group() == {"FINISHED"}
        group = L.active
        group.name = "Group"
        mask(group, "Cut", kind, mode="SUBTRACT")

        def go():
            L.active = cut
            assert ops.layer.delete() == {"FINISHED"}
        moved("a Multiply layer in a group whose " + kind + " mask's layer is deleted", go)


def masked_away():
    """Intersected with an empty layer, nothing of it shows; its Alpha Mask's picture, of that empty layer, is an image
    cleared with nothing drawn in it before the layer is laid on through its Shape Mask."""
    scene()
    art = box("Art", -0.9, -0.6, 0.4, 0.5, (1, 0, 0, 0.5))
    assert ops.layer.new() == {"FINISHED"}
    empty = L.active
    empty.name = "Empty"
    mask(art, "Empty", "SHAPE", mode="INTERSECT")
    mask(art, "Empty", "ALPHA", mode="SUBTRACT")
    mask(empty, "Art", "SHAPE")
    for name, how in (("viewport", {}), ("solid", {"solid": True}), ("render", {"final": True})):
        shot, _ = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, **how)
        at = (H // 2 * W + W // 2 - 60) * 4
        assert shot[at] == shot[at + 1] == shot[at + 2], ("a layer masked away shows in the", name, tuple(shot[at:at + 4]))
    print("a layer masked away ok")


def blended_leaves_edges(what):
    """A blended layer cut by a shape's outline: where it lays nothing itself, the edges under it are as without it."""
    scene()
    shape = box("Turned", -0.6, -0.5, 0.5, 0.6, (.8, .7, .1, 1))
    shape.add_primitive("CIRCLE", [(-1.2, -.3), (-.4, .3)], fill=True)
    shape.rotation = 13
    # (Two corners of the frame: its picture reaches over all between them, clear there.)
    far = box("Far", 1.2, 0.7, 1.4, 0.9, (.2, .6, .9, 1))
    far.add_primitive("BOX", [(-1.7, -.95), (-1.5, -.8)], fill=True)
    far.blend_mode = what
    mask(far, "Turned", "SHAPE", mode="SUBTRACT")
    for name, how in (("viewport", {}), ("solid", {"solid": True}), ("render", {"final": True})):
        far.visible = True
        shot, _ = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, **how)
        far.visible = False
        plain, _ = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, **how)
        assert shot != plain, (what, name, "the blended layer doesn't show")
        off = [i // 4 for i in range(0, len(shot), 4) if 60 < (i // 4) % W < 500 and
               any(abs(shot[i + c] - plain[i + c]) > 2 for c in range(4))]
        assert not off, (what, "blended changes edges it doesn't reach in the", name, len(off), tuple(shot[off[0] * 4:off[0] * 4 + 4]),
                         tuple(plain[off[0] * 4:off[0] * 4 + 4]))
    print("edges under a blended", what, "ok")


def faded_white_multiplied():
    """White at half strength, multiplied, changes nothing it lies on: what is under keeps its own share."""
    scene()
    box("Under", -0.8, -0.6, 0.8, 0.6, (.3, .6, .2, 1))
    white = box("White", -0.4, -0.3, 0.4, 0.3, (1, 1, 1, 1))
    white.blend_mode = "MULTIPLY"
    white.opacity = .5
    for name, how in (("viewport", {}), ("solid", {"solid": True}), ("render", {"final": True})):
        white.visible = True
        shot, _ = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, **how)
        white.visible = False
        plain, _ = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, **how)
        most = max(abs(a - b) for a, b in zip(shot, plain))
        assert most <= 3, ("white multiplied changes what is under it", name, most)
    print("white multiplied ok")


def shown_again():
    """A masked layer's drawing taken away and put back, and moved out of its mask and back: there again, not taken for
    drawn already because the drawing it had last is the same."""
    for kind in ("ALPHA", "SHAPE"):
        scene()
        box("Base", -0.6, -0.5, 0.6, 0.5, (0.9, 0.9, 0.2, 1)).opacity = 0.5
        art = box("Art", -0.3, -0.2, 0.1, 0.2, (0, 0, 1, 1))
        mask(art, "Base", kind)

        def go(how):
            if how == "deleted":
                assert ops.mesh.select_all() == {"FINISHED"} and ops.mesh.delete() == {"FINISHED"}
            elif how == "moved out":
                ops.mesh.select_all()
                assert ops.mesh.translate(move_x="1.2") == {"FINISHED"}
            else:
                assert ops.ed.undo() == {"FINISHED"}
        for how in ("deleted", "moved out"):
            moved("a drawing under a %s mask %s" % (kind, how), lambda: go(how))
            moved("a drawing under a %s mask %s, put back" % (kind, how), lambda: go("undo"))


def run():
    if _oanim.render_kept(W, H, ZOOM, 0.0, 0.0) is None:
        print("SKIPPED: no OpenGL here (run in a window)")
        return
    wrong = []
    checks = [lambda k=k, h=h: masked_by_group(k, h) for k in ("SHAPE", "ALPHA")
              for h in ("hidden", "faded away", "masked itself")]
    checks += [lambda k=k, c=c: gradient(k, c) for k in ("SHAPE", "ALPHA") for c in ("moved", "given")]
    checks += [loop, loop_and_other, loop_hidden, blended_in_group, masked_away, shown_again, faded_white_multiplied]
    checks += [lambda w=w: blended_leaves_edges(w) for w in ("OVERLAY", "MULTIPLY")]
    for check in checks:
        try:
            check()
        except AssertionError as e:
            wrong.append(str(e))
    assert not wrong, "\n".join([str(len(wrong)) + " wrong:"] + wrong)
    print("test_partial_masks: ok")


run()
