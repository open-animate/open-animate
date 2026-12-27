"""Playback's frame cache (each frame's picture kept): a viewport render works out a key from
everything its image is drawn from, before making or drawing anything, and stops there when the cache has that image.
Here a renderer kept from render to render keeps the key of every image it drew whole; each render it draws is compared
with a fresh renderer's, which draws everything.

Checked: a frame seen before isn't drawn again (nor anything made or drawn for it, even long after), a held pose is the
frame before's image, another view or way of drawing is another image, an edit draws every frame anew, and a frame
drawn right after one taken from the cache is right (the renderer keeps what the last drawn image was drawn from, to
draw only what changed over it).

Background runs have no GL: there this only says it was skipped. Run it in a window (a private copy, over remote
control) for the real check:
    OpenAnimate --python tests/test_frame_cache.py   (or run_python over remote control)
"""

import math
import os

import oanim
from oanim import _oanim

ops = oanim.ops
layers = oanim.data.layers
W, H = 480, 270


def pen(ps):
    ops.draw.preset_load(name="Ink")
    assert ops.brush.setting_set(setting="stabilizeWindow", value="0", target="TOOL") == {"FINISHED"}
    oanim.wm.set_draw(line_width=14.0 * ps, line_color=(0.1, 0.1, 0.1, 1.0))


def stroke(points, ps):
    rows = ["%r,%r,0.8,%r" % (x * ps, y * ps, 0.012 * i) for i, (x, y) in enumerate(points)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}


def wave(x0, y0, length=200.0, amp=20.0, count=30):
    return [(x0 + length * i / count, y0 + amp * math.sin(i / 4.0)) for i in range(count + 1)]


def render(what, touch=True, expect=None, cx=0.0):
    """The kept renderer's render (frame cache on): whether it came from the cache; drawn, it must match a fresh one.
    `touch`: every layer given a new revision first, as the app does when the frame changes."""
    oanim.wm.render_stats()
    pixels, _, cached = _oanim.render_kept(W, H, ZOOM, cx, 0.0, cache=True, touch=touch)
    if expect is not None:
        assert cached == expect, (what, "cached" if cached else "drawn", "expected the other")
    if cached:
        stats = oanim.wm.render_stats()
        assert [s["cached"] for s in stats] == [True], (what, stats)
        assert stats[0]["drawings_made"] == 0 and not stats[0]["calls"], (what, "made or drew", stats[0])
    if not cached:
        truth, _ = _oanim.render_kept(W, H, ZOOM, cx, 0.0, fresh=True)
        differ = sum(1 for i in range(0, len(pixels), 4)
                     if max(abs(pixels[i + c] - truth[i + c]) for c in range(4)) > 2)
        assert differ == 0, (what, "pixels differing", differ)
    return cached


ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document
PS = 2.0 / doc.height
ZOOM = H / 2.4
if _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, forget=True) is None:
    print("test_frame_cache: skipped (no GL in a background run)")
else:
    oanim.wm.set_render_stats(True)
    doc.frame_current = 0
    # A drawing that moves from frame 1 to 5 and holds after, and one that stays.
    assert ops.layer.new() == {"FINISHED"}
    still = layers.active
    still.name = "still"
    pen(PS)
    stroke(wave(-300.0, -150.0), PS)
    assert ops.layer.new() == {"FINISHED"}
    moving = layers.active
    moving.name = "moving"
    pen(PS)
    stroke(wave(-100.0, 80.0), PS)
    doc.frame_current = 1
    moving.location_x = -0.4
    doc.frame_current = 5
    moving.location_x = 0.4
    doc.frame_current = 0

    # The first time through: each frame drawn, but those holding the pose before (6 and 7 hold 5).
    for f in range(1, 8):
        doc.frame_current = f
        render("frame %d first" % f, expect=f >= 6)
    # Again: every one from the cache.
    for f in range(1, 8):
        doc.frame_current = f
        render("frame %d again" % f, expect=True)
    # The same frame seen from elsewhere (panned), or drawn another way (Classic), is another image.
    doc.frame_current = 3
    render("frame 3 panned", touch=False, expect=False, cx=0.3)
    oanim.wm.set_shading("gpu_geometry", False)
    render("frame 3 drawn Classic", touch=False, expect=False)
    oanim.wm.set_shading("gpu_geometry", True)
    render("frame 3 as before", touch=False, expect=True)
    # A frame whose drawings the renderer has since let go (unused for 120 renders: both hidden) still comes from the
    # cache without making any of them again.
    still.visible = moving.visible = False
    for k in range(130):
        _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, touch=True)
    still.visible = moving.visible = True
    doc.frame_current = 1
    render("frame 1 long after", expect=True)

    # An edit (on the setup frame: every frame's): each frame's image another, drawn anew (and right).
    doc.frame_current = 0
    still.opacity = 0.7
    for f in range(1, 8):
        doc.frame_current = f
        render("frame %d after an edit" % f, expect=f >= 6)

    # A frame taken from the cache, then an edit of the layer that stays: the moving one has no new revision since the
    # frame was taken, but the last image drawn shows it where it was at frame 2. Frame 2 drawn whole twice first, so
    # the renderer keeps an image of its unchanged layers (Layer Caching's runs) and takes a layer with no new revision
    # as it was last drawn. A picture in front (off to the side) makes every render draw its whole image (only those
    # make runs).
    doc.frame_current = 0
    assert ops.media.add(filepath=os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "media",
                                               "still.png")) == {"FINISHED"}
    front = layers.active
    front.location_x = 40.0
    front.media_guide = False
    front.media_in_front = True
    doc.frame_current = 4
    render("frame 4 with a picture in front", expect=False)
    doc.frame_current = 2
    render("frame 2 with a picture in front", expect=False)
    for k in range(2):
        _oanim.render_kept(W, H, ZOOM, 0.0, 0.0)
    doc.frame_current = 4
    render("frame 4", expect=True)
    still.opacity = 0.5
    render("frame 4 with the layer that stays edited", touch=False, expect=False)
    oanim.wm.set_render_stats(False)
    print("test_frame_cache: OK")
