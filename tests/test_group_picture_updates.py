"""A group drawn as one image (masked by an Alpha Mask, or faded) is drawn again when only what it draws beside its own
layers' look changes: a layer outside it clipped onto one inside (Clip to Layers) moved, recoloured, hidden or faded, or
the order its layers are drawn in. A pupil clipped to an eye white in a masked group stayed where it was when a jump to
another frame moved it alone.

The pictures need GL: background runs only check that the piece is drawn inside the group. Run it in a window (a private
copy, over remote control):
    OpenAnimate --python tests/test_group_picture_updates.py
"""

import oanim
from oanim import _oanim

layers = oanim.data.layers
doc = oanim.data.document
ops = oanim.ops
W = H = 160
ZOOM = 20.0  # pixels a document unit: the view is 8 units across, centred on 0
RED, GREEN, BLUE, GREY = (1.0, 0.0, 0.0, 1.0), (0.0, 1.0, 0.0, 1.0), (0.0, 0.0, 1.0, 1.0), (0.5, 0.5, 0.5, 1.0)


def find(name):
    return next(l for l in layers.all() if l.name == name)


def square(name, x0, x1, y0, y1, color):
    ops.layer.new()
    l = layers.active
    l.name = name
    assert l.add_primitive("BOX", [(x0, y0), (x1, y1)], fill=True)
    l.set_shape_style(0, fill=color, has_outline=False)
    return l


def pick(*names):
    for l in layers.all():
        l.select = False
    for name in names[:-1]:
        find(name).select = True
    layers.active = find(names[-1])


def scene(faded=False):
    """White and spot in a group drawn as one image, the pupil outside it clipped to white: at x -1 on frame 0, at 1 on
    frame 20. The spot goes behind white on frame 30."""
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    for l in list(layers.all()):
        l.visible = False
    square("white", -3.0, 3.0, -2.0, 2.0, GREY)
    square("spot", -2.5, -1.5, 1.0, 1.8, BLUE)
    square("brow", -3.5, 3.5, 1.5, 3.0, GREEN).visible = False
    square("pupil", -0.5, 0.5, -0.5, 0.5, RED)
    pick("white", "spot")
    assert ops.layer.group() == {"FINISHED"}
    layers.active.name = "eye"
    if faded:
        find("eye").opacity = 0.5
    else:
        assert ops.mask.add(sources="brow", mode="SUBTRACT", kind="ALPHA") == {"FINISHED"}
    pick("pupil")
    assert ops.mask.clip_to_layers(layer="pupil", sources="white") == {"FINISHED"}
    find("pupil").location_x = -1.0
    for frame, x in ((10, -1.0), (20, 1.0)):
        doc.frame_current = frame
        find("pupil").location_x = x
        find("pupil").keyframe_insert("position")
    doc.frame_current = 30
    assert ops.layer.draw_order_set(layer="spot", mode="BEHIND", target="white") == {"FINISHED"}
    doc.frame_current = 0


def picture(fresh):
    return _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=fresh, touch=True, solid=True)[0]


def at(pixels, x, y):
    i = (int(H / 2 - y * ZOOM) * W + int(W / 2 + x * ZOOM)) * 4
    return tuple(round(v / 255.0, 1) for v in pixels[i:i + 3])


def check(what):
    """The picture kept from the last one is the one made anew."""
    kept, new = picture(False), picture(True)
    far = sum(max(abs(kept[i + k] - new[i + k]) for k in range(4)) > 24 for i in range(0, len(new), 4))
    assert far == 0, (what, far, "pixels left as they were")
    return new


scene()
drawn = [l for l, _ in _oanim.draw_order_steps()]
assert find("pupil")._id in drawn, drawn

if _oanim.render_kept(W, H, ZOOM, 0.0, 0.0) is None:
    print("group picture updates: pixel checks skipped (no GL in a background run)")
else:
    for faded in (False, True):
        scene(faded)
        which = "faded" if faded else "masked"
        red = 0.5 if faded else 1.0
        here = check((which, "first"))
        assert at(here, -1.0, 0.0)[0] == red and at(here, 1.0, 0.0)[1] > 0.0, (at(here, -1.0, 0.0), at(here, 1.0, 0.0))
        # Moved alone, by jumps to and fro.
        for frame in (20, 0, 20, 25, 10, 20, 0):
            doc.frame_current = frame
            now = check((which, "frame", frame))
            side = 1.0 if frame >= 20 else -1.0
            assert at(now, side, 0.0)[1] == 0.0 and at(now, -side, 0.0)[1] > 0.0, (which, frame)
        # The order in the group alone: the pupil stays where it is from 20 to 30.
        for frame, shown in ((20, True), (30, False), (20, True), (30, False)):
            doc.frame_current = frame
            now = check((which, "order", frame))
            blue = at(now, -2.0, 1.2)
            assert (blue[2] > blue[0]) == shown, (which, "order", frame, blue)
        # Recoloured, faded and hidden.
        doc.frame_current = 0
        check((which, "back"))
        pupil = find("pupil")
        pupil.set_shape_style(0, fill=BLUE)
        assert at(check((which, "recoloured")), -1.0, 0.0)[0] == 0.0
        pupil.opacity = 0.5
        assert at(check((which, "faded pupil")), -1.0, 0.0)[0] > 0.0
        pupil.visible = False
        now = check((which, "hidden"))
        assert at(now, -1.0, 0.0) == at(now, 1.0, 0.0)
    print("group picture updates: pixel checks done")
print("group picture updates: ok")
