"""Partial renders (only the canvas's stale tiles drawn again, and a vector layer only over a
line's box): a viewport render where a few layers changed draws only where they drew and draw now, over the last
render's image. Each edit here is rendered by a renderer kept from render to render and by a fresh one drawing
everything; the two must match, and the kept one must have drawn only part of the image (a line added to a big
drawing of glazed lines took most of a second at 5120 x 2816 before).

Background runs have no GL: there this only says it was skipped. Run it in a window (a private copy, over remote
control) for the real check:
    OpenAnimate --python tests/test_partial_render.py   (or run_python over remote control)
"""

import math
import os

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
layers = oanim.data.layers
W, H = 960, 540
HERE = os.path.dirname(os.path.abspath(__file__)) if "__file__" in globals() else os.path.join(os.getcwd(), "tests")
STILL = os.path.join(HERE, "data", "media", "still.png")


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def pen(traced, ps):
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    wm.set_draw(line_width=18.0 * ps, line_color=(0.2, 0.3, 0.8, 1.0) if traced else (0.1, 0.1, 0.1, 1.0))
    tool("drawPressure", 1)
    tool("drawOpacityPressure", 1)


def stroke(points, ps, fade=False):
    n = len(points)
    rows = ["%r,%r,%r,%r" % (x * ps, y * ps, (1.0 - 0.9 * i / n) if fade else 0.8, 0.012 * i)
            for i, (x, y) in enumerate(points)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}


def wave(x0, y0, length=300.0, amp=30.0, count=40):
    return [(x0 + length * i / count, y0 + amp * math.sin(i / 4.0)) for i in range(count + 1)]


def compare(what, expect_partial=True, most_area=0.5):
    kept = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0)
    whole = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True)
    pixels, redrawn = kept
    truth, _ = whole
    worst, differ = 0, 0
    for i in range(0, len(pixels), 4):
        d = max(abs(pixels[i + c] - truth[i + c]) for c in range(4))
        if d > worst:
            worst = d
        if d > 2:
            differ += 1
    assert differ == 0, (what, "pixels differing", differ, "most", worst, "redrawn", redrawn)
    if expect_partial:
        assert redrawn is not None, (what, "drew all of it")
        x0, y0, x1, y1 = redrawn
        area = max(x1 - x0, 0) * max(y1 - y0, 0)
        assert area <= most_area * W * H, (what, redrawn)
    return redrawn


ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document
doc.frame_current = 0
PS = 2.0 / doc.height
ZOOM = H / 2.4
if _oanim.render_kept(W, H, ZOOM, 0.0, 0.0) is None:
    print("test_partial_render: skipped (no GL in a background run)")
else:
    # Plain ink lines, glazed Traced lines fading out (the stamps laid alone), and a layer shown inside the ink.
    assert ops.layer.new() == {"FINISHED"}
    ink = layers.active
    ink.name = "ink"
    pen(False, PS)
    for k in range(5):
        stroke(wave(-450.0, -200.0 + 90.0 * k), PS)
    assert ops.layer.new() == {"FINISHED"}
    glaze = layers.active
    glaze.name = "glaze"
    pen(True, PS)
    for k in range(4):
        stroke(wave(0.0, -180.0 + 100.0 * k, amp=40.0), PS, fade=True)
    assert ops.layer.new() == {"FINISHED"}
    art = layers.active
    art.name = "art"
    art.add_curve([(-1.5, -0.5), (-0.2, -0.5), (-0.2, 0.5), (-1.5, 0.5)], closed=True, fill=True)
    assert ops.mask.add(sources="ink", mode="ADD") == {"FINISHED"}
    # A picture (a guide, not drawn) masking a glazed layer of its own, far from the edits below: an undo touches
    # every layer, and it mustn't look changed for that (its picture is what it shows, not its revision).
    assert ops.media.add(filepath=STILL) == {"FINISHED"}
    picture = layers.active
    assert ops.layer.new() == {"FINISHED"}
    fern = layers.active
    fern.name = "fern"
    pen(True, PS)
    for k in range(3):
        stroke(wave(-450.0, -230.0 + 60.0 * k, length=200.0, amp=20.0), PS, fade=True)
    assert ops.mask.add(sources=picture.name, mode="ADD") == {"FINISHED"}
    fern.location_x = 1.6
    fern.location_y = 0.55

    _oanim.render_kept(W, H, ZOOM, 0.0, 0.0)
    nothing = compare("nothing changed")
    assert nothing[0] >= nothing[2] or nothing[1] >= nothing[3], ("drew something", nothing)

    def inside(box, lo, hi, what):
        """The box (pixels, y up) within lo..hi (document units, around the view's middle)."""
        to_px = lambda x, y: (W * 0.5 + x * ZOOM, H * 0.5 + y * ZOOM)
        (x0, y0), (x1, y1) = to_px(*lo), to_px(*hi)
        assert box[0] >= x0 - 6 and box[1] >= y0 - 6 and box[2] <= x1 + 6 and box[3] <= y1 + 6, (what, box, (x0, y0, x1, y1))

    # A line added to the glazed layer: only around the line, not the whole layer (only a
    # line's box).
    layers.active = glaze
    pen(True, PS)
    new_line = wave(60.0, 230.0, length=120.0, amp=12.0, count=20)
    stroke(new_line, PS, fade=True)
    box = compare("glazed line added", most_area=0.15)
    assert box[2] > box[0] and box[3] > box[1], box
    pad = 20.0 * PS
    inside(box, (60.0 * PS - pad, 218.0 * PS - pad), (180.0 * PS + pad, 242.0 * PS + pad), "glazed line added")

    # A point of the glazed layer's first line moved: around that line alone.
    i = 3
    x, y = glaze.points[i][0], glaze.points[i][1]
    glaze.set_point(i, (x, y + 15.0 * PS))
    box = compare("glazed point moved")
    inside(box, (-pad, -220.0 * PS - pad), (300.0 * PS + pad, -140.0 * PS + pad), "glazed point moved")

    # An ink line added: the art masked by the ink changes with it.
    layers.active = ink
    pen(False, PS)
    stroke(wave(-420.0, 240.0, length=200.0), PS)
    compare("ink line added under a mask")

    # Undone: what it drew goes again (where it was is drawn anew).
    assert ops.ed.undo() == {"FINISHED"}
    compare("undo")
    assert ops.ed.undo() == {"FINISHED"}
    box = compare("undo point moved")
    inside(box, (-pad, -220.0 * PS - pad), (300.0 * PS + pad, -140.0 * PS + pad), "undo point moved")
    assert ops.ed.undo() == {"FINISHED"}
    box = compare("undo glazed line")
    inside(box, (60.0 * PS - pad, 218.0 * PS - pad), (180.0 * PS + pad, 242.0 * PS + pad), "undo glazed line")

    # The glazed layer faded, its drawing as it was: all of where it draws, not only steps that differ (none do).
    glaze.opacity = 0.6
    compare("glazed layer faded")

    # The glazed layer moved: where it was and where it is.
    glaze.location_x = 0.15
    glaze.location_y = -0.1
    compare("glazed layer moved")

    # A gradient (filling the camera frame) masked to a small spot by an Alpha Mask that starts with nothing, as
    # A test rig's eye gradients: the camera moved changes its frame, but only inside the spot can it show, so only
    # there is drawn anew (the whole canvas was, each camera step: 0.05 to 0.5 seconds).
    camera = oanim.data.camera
    assert ops.layer.new() == {"FINISHED"}
    spot = layers.active
    spot.name = "spot"
    spot.add_curve([(0.9, -0.9), (1.2, -0.9), (1.2, -0.6), (0.9, -0.6)], closed=True, fill=True)
    assert ops.layer.new_gradient(x1="-1", y1="0", x2="1", y2="0") == {"FINISHED"}
    tint = layers.active
    tint.name = "tint"
    assert ops.mask.add(sources="spot", mode="ADD", kind="ALPHA") == {"FINISHED"}
    assert tint.masks[0]["start"] == "NOTHING", tint.masks
    _oanim.render_kept(W, H, ZOOM, 0.0, 0.0)
    camera.location_x = 0.05
    box = compare("camera moved under a masked gradient", most_area=0.05)
    inside(box, (0.9 - 0.1, -0.9 - 0.1), (1.2 + 0.1, -0.6 + 0.1), "camera moved under a masked gradient")

    # The same gradient inside a group that the spot masks, the gradient itself unmasked: the group's mask bounds it.
    assert ops.mask.remove(index=0) == {"FINISHED"}
    assert ops.layer.group() == {"FINISHED"}
    held = layers.active
    assert held.type == "GROUP" and [c.name for c in held.children] == ["tint"], (held.type, held.children)
    assert ops.mask.add(sources="spot", mode="ADD", kind="ALPHA") == {"FINISHED"}
    # Drawn first at another view and then back at this one, as a pan or the canvas going onto the camera's pixels at
    # rest draws it: the render at the new view notes what it drew, so the next camera step draws only part again.
    _oanim.render_kept(W, H, ZOOM, 0.3, 0.0)
    _oanim.render_kept(W, H, ZOOM, 0.0, 0.0)
    camera.location_x = 0.1
    box = compare("camera moved under a masked group", most_area=0.05)
    inside(box, (0.9 - 0.1, -0.9 - 0.1), (1.2 + 0.1, -0.6 + 0.1), "camera moved under a masked group")

    # A mask that starts with everything shown and takes the spot away bounds nothing: all of it drawn again.
    assert ops.mask.remove(index=0) == {"FINISHED"}
    assert ops.mask.add(sources="spot", mode="SUBTRACT", kind="ALPHA") == {"FINISHED"}
    assert held.masks[0]["start"] != "NOTHING", held.masks
    _oanim.render_kept(W, H, ZOOM, 0.0, 0.0)
    camera.location_x = 0.15
    assert compare("camera moved under a gradient with a hole", expect_partial=False) is None

    # A layer left with nothing and then given back the very drawing it had shows it again: a line undone and redone,
    # and every point deleted and that undone.
    assert ops.layer.new() == {"FINISHED"}
    bare = layers.active
    bare.name = "bare"
    pen(False, PS)
    compare("an empty layer", expect_partial=False)
    stroke(wave(-300.0, 30.0), PS)
    compare("a line on an empty layer", expect_partial=False)
    assert ops.ed.undo() == {"FINISHED"}
    compare("its line undone", expect_partial=False)
    assert bare.point_count == 0, bare.point_count
    assert ops.ed.redo() == {"FINISHED"}
    assert bare.point_count > 0
    compare("its line redone", expect_partial=False)
    bare.select_points(range(bare.point_count))
    assert ops.mesh.delete_points() == {"FINISHED"}
    assert bare.point_count == 0, bare.point_count
    compare("all its points deleted", expect_partial=False)
    assert ops.ed.undo() == {"FINISHED"}
    assert bare.point_count > 0
    compare("its points back", expect_partial=False)
    # A group laid on as one (faded, or blended): a layer deleted from it goes from the image, though it lies away from
    # what is left of the group; and so does one of a group inside it, and one moved out behind something.
    for look, opacity, inner in (("SCREEN", 1.0, False), ("NORMAL", 0.5, False), ("NORMAL", 0.5, True)):
        ops.wm.read_homefile(confirmed="1")
        oanim.data.document.frame_current = 0
        for name, x in (("Stays", -0.9), ("Goes", 0.6), ("Goes too", 0.2)):
            assert ops.layer.new() == {"FINISHED"}
            one = layers.active
            one.name = name
            one.add_primitive("CIRCLE", [(x, 0.0), (x + 0.3, 0.3)], fill=True)
            one.set_shape_style(0, fill=(0.8, 0.3, 0.2, 1.0))
        if inner:
            layers.active = next(l for l in layers.all() if l.name == "Goes")
            for l in layers.all():
                l.selected = l.name in ("Goes", "Goes too")
            assert ops.layer.group() == {"FINISHED"}
        for l in layers.all():
            l.selected = l.parent is None
        layers.active = next(l for l in layers.all() if l.parent is None)
        assert ops.layer.group() == {"FINISHED"}
        layers.active.blend_mode = look
        layers.active.opacity = opacity
        group_seen = lambda **k: _oanim.render_kept(W, H, 270.0, 0.0, 0.0, **k)
        group_seen(renderer=90, touch=True)
        group_seen(renderer=90, touch=True)
        for name in ("Goes", "Goes too"):
            gone = next(l for l in layers.all() if l.name == name)
            for l in layers.all():
                l.selected = l.id == gone.id
            layers.active = gone
            assert ops.layer.delete() == {"FINISHED"}
            kept_now, part = group_seen(renderer=90, touch=True)
            assert part is not None, (look, inner, name, "drawn in part")
            assert kept_now == group_seen(fresh=True)[0], (look, inner, name, "deleted from a group, still in the image")
    print("test_partial_render: OK")
