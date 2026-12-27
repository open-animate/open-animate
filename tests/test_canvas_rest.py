"""A view's canvas at a zoom's rest: when it is drawn anew and what is shown until then (viewport_canvas_frame).

- The rest comes by the wheel's rhythm: a wheel turned a notch at a time counts as zooming for 2.5 times the gap
  between its notches (0.15 s at least, 0.5 at most), so a slow wheel isn't drawn anew between each notch.
- A new plan's images are made ahead, one a frame (SceneRenderer::prepare_targets), the last picture shown as it is
  meanwhile: made all on the rest's frame, a test rig zoomed out past the camera made up to 1.8 GB of images at once,
  frames of 50 to 415 ms; ahead, its slowest frame of a zoom out and back was 39 ms.
- A view whose last full redraw was quick (under a 60 fps frame) isn't held while it zooms: each step drawn, while its
  canvas keeps its size (at a new size it is held as a slow view is).
- A rest half made (its images being made ahead) is dropped when the zoom goes on.
- A camera canvas's images are kept through a smaller canvas (SceneRenderer::set_roomy), and no GPU image is deleted
  while a view moves (gpu::deletes_hold): a rest at another size made a new set and deleted the last, hundreds of
  megabytes each way, and the card stalled 0.3 to 1.9 s when the zoom went on.

Run with:  OpenAnimate --background --python tests/test_canvas_rest.py
For the images made ahead (a window's OpenGL):  OpenAnimate --python tests/test_canvas_rest.py
"""
import _oanim
import oanim

doc = oanim.data.document
W, H = 1200, 800
DENSITY = doc.height / 2.0
STEP = 2.0 ** 0.125


def wheel(start, notches, gap, factor, after=1.0, frame=0.04):
    """Frames 25 a second while a wheel turns `notches` notches `gap` seconds apart (each zooming by `factor`), then
    `after` seconds still: [(seconds, zoom, 0, 0)], and the frame of the last notch."""
    frames, t, zoom = [], 0.0, start
    frames.append((t, zoom, 0.0, 0.0))
    last = 0
    for n in range(notches):
        stop = t + gap
        while t + frame < stop - 1e-9:
            t += frame
            frames.append((t, zoom, 0.0, 0.0))
        t = stop
        zoom *= factor
        frames.append((t, zoom, 0.0, 0.0))
        last = len(frames) - 1
    end = t + after
    while t + frame < end:
        t += frame
        frames.append((t, zoom, 0.0, 0.0))
    return frames, last


oanim.wm.set_shading("camera_detail", True)

# --- The rest by the wheel's rhythm: notches 0.2 s apart (a slow wheel), each an eighth of a level out, over two
# levels. With a fixed 0.15 s the canvas was drawn anew between notches, a whole canvas each time.
frames, last = wheel(DENSITY * 0.6, 16, 0.2, 1.0 / STEP)
got = _oanim.viewport_canvas_frames(W, H, frames)
assert got[0] == "full", got[:3]
during = got[1:last + 1]
assert "full" not in during, ("not drawn anew between a slow wheel's notches", during)
after = got[last + 1:]
assert after.count("full") == 1, ("drawn once it stops", after)
waited = frames[last + 1 + after.index("full")][0] - frames[last][0]
assert 0.45 <= waited <= 0.56, ("2.5 times the notches' gap after the last, at most 0.5 s", waited)
# A single notch after a pause: the rest 0.15 s after it, as before.
frames, last = wheel(DENSITY * 0.6, 1, 1.0, 1.0 / STEP ** 8)
got = _oanim.viewport_canvas_frames(W, H, frames)
waited = frames[last + 1 + got[last + 1:].index("full")][0] - frames[last][0]
assert 0.14 <= waited <= 0.21, ("a single notch rests at 0.15 s", waited, got)
# A smooth zoom's frames (25 a second, each changing the zoom) are a glide, not notches: 0.15 s too.
frames, last = wheel(DENSITY * 0.6, 20, 0.04, 1.0 / STEP)
got = _oanim.viewport_canvas_frames(W, H, frames)
waited = frames[last + 1 + got[last + 1:].index("full")][0] - frames[last][0]
assert 0.14 <= waited <= 0.21, ("a glide rests at 0.15 s", waited)

# --- Images made ahead: three frames to make them, the last picture kept meanwhile (never blank), then drawn in full
# once. Two levels out, so the plan's size changes.
frames, last = wheel(DENSITY * 0.6, 16, 0.04, 1.0 / STEP)
plain = _oanim.viewport_canvas_frames(W, H, frames)
made = _oanim.viewport_canvas_frames(W, H, frames, prepare=3)
rest = plain[last + 1:].index("full") + last + 1
assert made[:rest] == plain[:rest], ("the same until the rest", made[:rest], plain[:rest])
assert made[rest:rest + 3] == ["preparing"] * 3 and made[rest + 3] == "full", ("made ahead, then drawn", made[rest:])
assert made[rest + 4:].count("full") == 0, ("drawn once", made[rest:])
# Three views at rest together: each takes the frame's turn in turn, making its images or drawing, never two a frame.
views = _oanim.viewport_canvas_frames(W, H, frames, views=3, prepare=2)
for row in views:
    assert sum(what in ("preparing", "full") for what in row) <= 1 or row == views[0], ("one a frame", row)
for v in range(3):
    column = [row[v] for row in views[last + 1:]]
    assert column.count("full") == 1 and column.count("preparing") == 2, ("each made ahead, then drawn", v, column)

# --- A rest half made is dropped when the zoom goes on: none of the frames zooming again shows it being made, and the
# next rest makes its own.
frames, last = wheel(DENSITY * 0.6, 16, 0.04, 1.0 / STEP)
made = _oanim.viewport_canvas_frames(W, H, frames, prepare=5)
first = made.index("preparing")
t = frames[first + 1][0]
zoom = frames[first + 1][1]
again = list(frames[:first + 2])
# (Back in, so the last picture covers the view and the next rest makes its images ahead too.)
for n in range(12):
    t += 0.04
    zoom *= STEP
    again.append((t, zoom, 0.0, 0.0))
resumed = len(again)
for n in range(40):
    t += 0.04
    again.append((t, zoom, 0.0, 0.0))
got = _oanim.viewport_canvas_frames(W, H, again, prepare=5)
assert got[first:first + 2] == ["preparing"] * 2, got[first - 2:first + 4]
assert "preparing" not in got[first + 2:resumed], ("dropped while zooming again", got[first:resumed])
after = got[resumed:]
assert after.count("preparing") == 5 and after.count("full") == 1, ("the next rest makes its own", after)

# --- A quick view zooming a camera canvas in: drawn at each step only while the canvas keeps its size; at a new size
# (zoomed in past where the camera's pixels fill it, the view's region) held to the rest, so no image is made mid-zoom.
frames, last = wheel(DENSITY * 0.25, 16, 0.04, STEP)
quick = _oanim.viewport_canvas_frames(W, H, frames, quick=True, sizes=True)
start = (quick[0][1], quick[0][2])
drawn_mid = [(w, h) for what, w, h in quick[1:last + 1] if what in ("stand_in", "full")]
assert drawn_mid and all(size == start for size in drawn_mid), ("nothing drawn mid-zoom at another size", start,
                                                                quick[:last + 1])
rest = [(what, w, h) for what, w, h in quick[last + 1:] if what == "full"]
assert len(rest) == 1 and (rest[0][1], rest[0][2]) != start, ("drawn at its new size once it stops", start, rest)

# --- A quick view (its full redraw under a 60 fps frame): zoomed in at the view's own pixels, each zoom step drawn
# instead of the last picture held (only a slow view shows its last picture meanwhile).
oanim.wm.set_shading("camera_detail", False)
frames, last = wheel(DENSITY * 2.0, 12, 0.04, STEP)
slow = _oanim.viewport_canvas_frames(W, H, frames)
quick = _oanim.viewport_canvas_frames(W, H, frames, quick=True)
assert set(slow[1:last + 1]) == {"held"}, ("slow: held while zooming", slow[:last + 1])
assert "held" not in quick and quick[1:last + 1].count("stand_in") == last, ("quick: each step drawn", quick)
oanim.wm.set_shading("camera_detail", True)

# --- The images made ahead are the ones the render takes (a window's OpenGL): a render at a new size after them makes
# none of its own.
if _oanim.render_kept(400, 240, 30.0, 0.0, 0.0) is None:
    print("canvas rest: no OpenGL here, images made ahead skipped")
else:
    assert oanim.ops.layer.new_gradient(x1="-3", y1="-2", x2="3", y2="2") == {"FINISHED"}
    gradient = oanim.data.layers.active
    oanim.ops.layer.new()
    art = oanim.data.layers.active
    assert art.add_primitive("BOX", [(-2.0, -2.0), (2.0, 2.0)], fill=True)
    art.opacity = 0.5
    renderer = 7
    sizes = ((1500, 900), (2300, 1700), (900, 700))
    # (What kinds of images a render takes depends on what it draws at that size: those its renders so far took are
    # made ahead, so first a render at each.)
    for w, h in sizes:
        _oanim.render_kept(w, h, 40.0, 0.0, 0.0, renderer=renderer)
    for w, h in ((w + 300, h + 140) for w, h in sizes):
        calls = _oanim.render_prepare_targets(w, h, renderer=renderer)
        assert calls < 64, ("all made in a few calls", calls)
        before = _oanim.gpu_targets()["made"]
        _oanim.render_kept(w, h, 40.0, 0.0, 0.0, renderer=renderer)
        assert _oanim.gpu_targets()["made"] == before, ("none made by the render", (w, h), calls)
        assert _oanim.render_prepare_targets(w, h, renderer=renderer) == 1, "at its own size: nothing to make"

    # A camera canvas's images (roomy) are kept through a smaller canvas and a new view: its picture, scratch images
    # and layer runs' images, none made; a picture exactly its size (not roomy) makes them anew. (The gradient, filling
    # the view, moved each render: drawn live, the layers either side of it in runs.)
    def made_by(renders, renderer, roomy):
        before = _oanim.gpu_targets()["made"]
        for i, (w, h, zoom) in enumerate(renders):
            gradient.location_x = 0.01 * (i % 2)
            assert _oanim.render_kept(w, h, zoom, 0.0, 0.0, renderer=renderer, roomy=roomy) is not None
        return _oanim.gpu_targets()["made"] - before
    big, small = (2300, 1700, 40.0), (1500, 1100, 30.0)
    for roomy, number in ((True, 11), (False, 12)):
        assert made_by([big] * 4, number, roomy) > 0, "layer runs' images made"
    kept = made_by([small] * 4, 11, True)
    remade = made_by([small] * 4, 12, False)
    assert kept == 0, ("roomy: nothing made at a smaller size", kept)
    assert remade > 0, ("exact: made anew (the test sees images made)", remade)
    # Its picture is as it would be drawn fresh at that size.
    a = _oanim.render_kept(small[0], small[1], small[2], 0.0, 0.0, renderer=11, roomy=True)[0]
    b = _oanim.render_kept(small[0], small[1], small[2], 0.0, 0.0, fresh=True)[0]
    assert a == b, "a smaller canvas in kept images draws the same picture"

    # While a view moves, nothing is deleted: a bigger canvas than the images hold lets them go (deleted later), and
    # they wait until deletes have been quiet a moment (gpu.DELETES_QUIET), then go one a tidy.
    import time
    _oanim.gpu_deletes(tidy=True)
    time.sleep(1.1)
    while _oanim.gpu_deletes(tidy=True) > 0:
        time.sleep(0.02)
    _oanim.gpu_deletes(hold=True)
    deleted = _oanim.gpu_targets()["deleted"]
    _oanim.render_kept(3200, 2400, 40.0, 0.0, 0.0, renderer=11, roomy=True)
    waiting = _oanim.gpu_deletes(hold=True, tidy=True)
    assert waiting > 0, "the runs' images let go of wait"
    assert _oanim.gpu_deletes(hold=True, tidy=True) == waiting, "none deleted while held"
    time.sleep(1.1)
    assert _oanim.gpu_deletes(tidy=True) == waiting - 1, "one a tidy once quiet"
    n = 0
    while _oanim.gpu_deletes(tidy=True) > 0 and n < 200:
        time.sleep(0.02)
        n += 1
    assert _oanim.gpu_deletes() == 0, "all deleted in the end"
print("canvas rest ok")
