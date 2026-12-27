"""Render images borrow shared depth-stencil buffers (depth slots, gpu_device_gl.cc).

Every render image made without a depth-stencil of its own (a view's kept picture, the scratch images of groups, masks
and brushed lines) borrows one from a pool shared on the GL context when it is bound, and gives it back when it is let
go of, or at the end of a render for a picture kept. A slot only grows, so a view's renders take the same ones again.
On a test rig each view's kept picture held its own 4x depth-stencil beside its 4x colour: seven of them were about
half of 1.06 GB at rest, and its zoom stalled while the card paged images in and out.

A brushed line's images (its own, the one it is drawn through and the one shown) are only the size of the line's box
too, placed where it is (as acquire_placed_target's other images), not the canvas's size.

Each scene is drawn with slots off (`_oanim.gpu_depth_slots(False)`: each image its own depth-stencil, as before) and
on: the same picture. Then a kept renderer draws again after another renderer used the slots, each change drawn into
part of its kept picture: the same as with slots off, and as a fresh renderer draws it.

The pictures need GL: background runs only check the switch. Run it in a window (a private copy, over remote control):
    OpenAnimate --python tests/test_depth_slots.py
"""

import oanim
from oanim import _oanim

layers = oanim.data.layers
ops = oanim.ops
W, H = 640, 480
ZOOM = 20.0


def square(name, x0, x1, y0=None, y1=None, color=(1.0, 0.0, 0.0, 1.0), opacity=1.0, line=None, hidden=False,
           ink=False):
    ops.layer.new()
    l = layers.active
    l.name = name
    if ink:
        ops.draw.preset_load(name="Ink")
    y0 = x0 if y0 is None else y0
    y1 = x1 if y1 is None else y1
    assert l.add_primitive("BOX", [(x0, y0), (x1, y1)], fill=True)
    style = {"fill": color}
    if line is None:
        style["has_outline"] = False
    else:
        style["line"], style["line_width"] = line
    l.set_shape_style(0, **style)
    if ink:
        assert _oanim.layer_shape_style(l._id, 0)["brush"], "a brushed line"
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


def apart(a, b):
    """Pixels that differ, and by most how much."""
    if a == b:
        return 0, 0
    differ = [i for i in range(0, len(a), 4) if a[i:i + 4] != b[i:i + 4]]
    return len(differ), max(abs(a[i + k] - b[i + k]) for i in differ for k in range(4))


def held(kind):
    return _oanim.gpu_memory().get(kind, (0, 0))[0]


def none_busy(label):
    on, slots = _oanim.gpu_depth_slots()
    assert not any(s[3] for s in slots), (label, "a slot still taken after the render", slots)


# --- The switch: on by default ----------------------------------------------------------------------------------
assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
assert _oanim.gpu_depth_slots()[0] is True, "on by default"
if _oanim.render_kept(64, 48, ZOOM, 0.0, 0.0) is None:
    assert _oanim.gpu_depth_slots(False)[0] is False
    assert _oanim.gpu_depth_slots(True)[0] is True
    print("depth slots: no OpenGL here, pictures skipped")
else:
    # Nested groups with masks (stencil inside stencil: a parent's must survive its child's), an Alpha Mask, a faded
    # group, Line: Under, brushed lines (their own images), a raster layer with a blend mode.
    face = square("face", -8.0, 8.0, -6.0, 6.0, color=(0.9, 0.8, 0.7, 1.0), line=((0.0, 0.0, 0.0, 1.0), 0.5))
    outer = new_group("outer")
    inner = new_group("inner")
    a = square("a", -5.0, 1.0, color=(1.0, 0.2, 0.1, 1.0), line=((0.1, 0.1, 0.4, 1.0), 0.4), ink=True)
    b = square("b", -1.0, 5.0, color=(0.1, 0.6, 0.2, 1.0), line=((0.0, 0.0, 0.0, 1.0), 0.3))
    mask_b = square("mask_b", -2.0, 2.5, hidden=True)
    into(a, inner)
    into(b, inner)
    into(inner, outer)
    layers.active = b
    assert ops.mask.add(sources="mask_b", mode="ADD", kind="ALPHA") == {"FINISHED"}
    layers.active = inner
    assert ops.mask.add(sources="face", mode="ADD") == {"FINISHED"}
    inner.opacity = 0.6
    hair = square("hair", -9.0, 9.0, 3.0, 9.0, color=(0.3, 0.2, 0.6, 1.0), line=((0.1, 0.0, 0.2, 1.0), 0.6))
    layers.active = hair
    assert ops.mask.add(sources="face", mode="ADD", line="UNDER") == {"FINISHED"}
    pen = square("pen", 4.0, 10.0, -9.0, -3.0, color=(0.2, 0.7, 0.9, 1.0), opacity=0.7,
                 line=((0.6, 0.1, 0.1, 1.0), 0.5), ink=True)
    ops.layer.new_raster()
    paint = layers.active
    _oanim.layer_raster_fill(paint._id, -1500, -1500, 1500, 1500, 0.4, 0.5, 0.9, 1.0)
    paint.blend_mode = "MULTIPLY"

    views = ((0.0, 0.0), (8.0, -5.0), (-14.0, 3.0))
    for (x, y) in views:
        _oanim.gpu_depth_slots(False)
        off = _oanim.render_kept(W, H, ZOOM, x, y, fresh=True)[0]
        _oanim.gpu_depth_slots(True)
        placed, lines = _oanim.placed_images(), _oanim.placed_line_images()
        on = _oanim.render_kept(W, H, ZOOM, x, y, fresh=True)[0]
        assert _oanim.placed_images() > placed, ((x, y), "no image of part of the canvas taken")
        # Each brushed line's own images placed (five, four panned left with the pen's line off the canvas): its own
        # image the canvas's size counts two fewer.
        least = 4 if (x, y) == (-14.0, 3.0) else 5
        assert _oanim.placed_line_images() >= lines + least, ((x, y), "brushed lines' images the canvas's size",
                                                              _oanim.placed_line_images() - lines, least)
        none_busy((x, y))
        n, most = apart(off, on)
        assert n == 0, ((x, y), "pictures differ", n, most)
    print("depth slots: pictures the same")

    # --- Kept pictures hold no depth-stencil of their own, and their renders take the same slots again.
    depth_before = held("depth and stencil")
    _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, renderer=11, touch=True)
    _oanim.render_kept(W, H, ZOOM, 8.0, -5.0, renderer=12, touch=True)
    assert held("depth and stencil") <= depth_before, ("a kept picture made its own depth-stencil",
                                                      depth_before, held("depth and stencil"))
    assert held("depth slots") > 0, "slots held"
    grown = _oanim.gpu_targets()["slots_grown"]
    for _ in range(3):
        _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, renderer=11, touch=True)
        _oanim.render_kept(W, H, ZOOM, 8.0, -5.0, renderer=12, touch=True)
    assert _oanim.gpu_targets()["slots_grown"] == grown, ("slots grown again for the same renders", grown,
                                                          _oanim.gpu_targets()["slots_grown"])
    none_busy("kept")
    print("depth slots: kept pictures share them")

    # --- A kept picture drawn again in part after another renderer used its slot: as with slots off, and as a fresh
    # renderer draws it whole.
    changes = ((b, 0.5), (hair, 0.8), (pen, 1.0), (b, 0.6), (pen, 0.7))
    pictures = {}
    for slots in (False, True):
        _oanim.gpu_depth_slots(slots)
        for l, _ in changes:
            l.opacity = {"b": 1.0, "hair": 1.0, "pen": 0.7}[l.name]
        kept = 21 if slots else 31
        _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, renderer=kept, touch=True)
        for n, (l, opacity) in enumerate(changes):
            _oanim.render_kept(W, H, ZOOM, -14.0, 3.0, renderer=kept + 1)
            l.opacity = opacity
            pictures[slots, n] = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, renderer=kept)
            fresh = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True)[0]
            count, most = apart(pictures[slots, n][0], fresh)
            assert count == 0, (slots, n, "drawn again in part, not as a fresh renderer draws it", count, most)
    for n in range(len(changes)):
        assert pictures[True, n][1] is not None, (n, "drew all of it")
        assert pictures[False, n][1] == pictures[True, n][1], (n, "drawn again in another part")
        count, most = apart(pictures[False, n][0], pictures[True, n][0])
        assert count == 0, (n, "drawn again in part, slots on and off differ", count, most)
    none_busy("partial")
    print("depth slots: drawn again in part ok")

    # --- A smaller view takes the slots already there (smallest that fits), growing none.
    grown = _oanim.gpu_targets()["slots_grown"]
    _oanim.render_kept(W // 2, H // 2, ZOOM, 0.0, 0.0, fresh=True)
    assert _oanim.gpu_targets()["slots_grown"] == grown, "a smaller render grew a slot"

    # --- Spares grown over: a wide view's scratch images, then a tall one's, leave one each kind as big as both each way
    # (a zoom resting at a wider canvas, then a taller one, takes it again rather than making a third).
    assert _oanim.gpu_spare_budget()[2] is True, "spares grown over by default"
    for outgrow in (False, True):
        _oanim.gpu_spare_budget(outgrow=outgrow)
        # (Bigger the second time, so the first time's spares don't fit.)
        long, short = (1100, 750) if outgrow else (1000, 700)
        _oanim.render_kept(long, short, ZOOM, 0.0, 0.0, fresh=True)
        _oanim.render_kept(short, long, ZOOM, 0.0, 0.0, fresh=True)
        # (As long as the long side both ways: stored in whole steps, the wide view's own is 1280 by 1024 already.)
        both = [sp for sp in _oanim.gpu_spares() if sp[0] >= long and sp[1] >= long and sp[0] * sp[1] <= 1280 * 1280]
        assert bool(both) == outgrow, (outgrow, "spares as big as both views", [sp[:4] for sp in _oanim.gpu_spares()])
    print("depth slots: spares grown over")
_oanim.gpu_spare_budget(outgrow=True)
_oanim.gpu_depth_slots(True)
print("depth slots ok")
