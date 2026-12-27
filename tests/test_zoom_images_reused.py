"""A zoom takes its renders' images again rather than making new ones at each step.

A test rig zoomed in on the face, a hand on the wheel (120 ticks): 541 images made, 322 to 378 spares (1 to 1.3 GB)
held, the card paging them (frames of 0.4 to 1.3 s on an 8 GB card; 36 over 50 ms in a private copy). Three causes,
each a section here, each checked against the old way through its switch:

1. A zoomed-out Traced line is painted in an image of its engine's pixels (SceneRenderer::acquire_sized_target). That
   image was made to its exact size, rounded to 256, and a spare was taken again only at that size; a line cut to the
   view asks for another size at each zoom or pan step. Now it is loose: any spare of its kind as big each way (not
   much bigger) serves it, and a new one grows over the spares it outgrew (`_oanim.sized_line_images(loose)`).
2. A loose image takes a spare up to 4.5 times its pixels, measured against the size asked; a small line's 64 by 64
   image is stored 256 by 256 (TARGET_STEP), 16 times, so no spare of its own kind ever fitted it again and every
   render made its small lines' images anew (240 in 60 ticks). Now measured against the size it would be stored at
   (`_oanim.gpu_spare_budget(fit_stored=)`).
3. A view's layer runs let go of (the view moved, stamps still being made) deleted their images, made anew at the same
   size at the next runs (240 of the view's size, 64 MB each, in 60 ticks). Now kept for the next runs, as a camera
   canvas's were (`_oanim.run_images_kept(on)`).

Each picture drawn in an image taken again is the same as one drawn in a new one. And deletes held while a view moves
wait only up to a budget (`_oanim.gpu_spare_budget(waiting=)`): a long zoom with no rest let them pile up, 4.4 GB after
45 s.

The pictures need GL: background runs only check the switches. Run it in a window (a private copy, over remote
control):
    OpenAnimate --python tests/test_zoom_images_reused.py
"""

import oanim
from oanim import _oanim

layers = oanim.data.layers
ops = oanim.ops
W, H = 640, 480
ZOOM = 10.0


def apart(a, b):
    if a == b:
        return 0, 0
    differ = [i for i in range(0, len(a), 4) if a[i:i + 4] != b[i:i + 4]]
    return len(differ), max(abs(a[i + k] - b[i + k]) for i in differ for k in range(4))


def made():
    return _oanim.gpu_targets()["made"]


def square(name, x0, x1, y0, y1, color, line=True):
    ops.layer.new()
    l = layers.active
    l.name = name
    assert l.add_primitive("BOX", [(x0, y0), (x1, y1)], fill=True)
    if line:
        l.set_shape_style(0, fill=color, line=(0.0, 0.0, 0.0, 1.0), line_width=0.5 if line is True else line)
        assert _oanim.layer_shape_style(l._id, 0)["brush"], "a brushed line (the default Round brush, a Traced line)"
    else:
        l.set_shape_style(0, fill=color, has_outline=False)
    return l


assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
assert _oanim.sized_line_images()[0] >= 0 and _oanim.sized_line_images(True) is not None
assert _oanim.gpu_spare_budget()[4] is True, "spares fitted by the size stored, by default"
assert _oanim.run_images_kept() is True, "run images kept, by default"
if _oanim.render_kept(64, 48, ZOOM, 0.0, 0.0) is None:
    assert _oanim.run_images_kept(False) is False and _oanim.run_images_kept(True) is True
    print("zoom images reused: no OpenGL here, pictures skipped")
else:
    # --- 1a. A zoomed-out line's image made from a bigger spare is drawn in all of it (acquire_sized_target's
    # target_resize to the size stored): taken again by a bigger line in the same render, that line is drawn whole, not
    # cut to the size the first asked for. A big face rendered alone leaves its image (1280 by 1024 at this zoom) a
    # spare; then a small face's line (an image of 1024 by 1024 asked for) under the big face's: the small one takes
    # the big spare, the big one the small one's image once it is done with, none made.
    def face(name, half):
        return square(name, -half, half, -0.75 * half, 0.75 * half, (0.9, 0.8, 0.7, 1.0))

    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    face("big", 1.5)
    _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True)
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    face("small", 1.0)
    face("big", 1.5)
    taken, new = _oanim.sized_line_images()
    shared = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True)[0]
    now = _oanim.sized_line_images()
    assert (now[0] - taken, now[1] - new) == (2, 0), ("both lines' images from the spare", now, taken, new)
    _oanim.sized_line_images(False)
    exact = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True)[0]
    _oanim.sized_line_images(True)
    count, most = apart(shared, exact)
    assert count == 0, ("a line drawn in an image taken again, after a smaller one in it, differs", count, most)
    print("zoom images reused: a spare's image taken again by a bigger line draws it whole")

    # --- 1b. A line whose paper is printed through it once in a mode other than Multiply takes two such images, the line
    # and the line through its paper. With a wide line's spare about, a tall narrow line's two are of two sizes: each is
    # drawn by its own size (placed by the first's in the second, the line came out squeezed out of it, or not at all).
    def papered(points):
        ops.layer.new()
        assert ops.draw.preset_load(name="Ink") == {"FINISHED"}
        for setting, value in (("grain", 1), ("grainName", "Pencil Paper"), ("grainScale", 0.1), ("grainDepth", 0.5),
                               ("grainMode", 2), ("grainRolling", 0), ("grainEachStamp", 0), ("dynamics", "{}")):
            assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, setting
        oanim.wm.set_draw(line_width=0.1, line_color=(0.0, 0.0, 0.0, 1.0), weld=False, fill=False, trim=False)
        samples = ";".join("%r,%r,1.0,%r" % (x, y, i * 0.01) for i, (x, y) in enumerate(points))
        assert ops.draw.stroke(samples=samples, pixel=2.0 / 1080.0) == {"FINISHED"}

    TALL = [(1.2, -0.9 + 0.05 * i) for i in range(25)]
    WIDE = [(-1.6 + 0.08 * i, 0.8) for i in range(41)]
    SCALE = 270.0  # (half size)
    pictures = []
    for wide in (False, True):
        assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
        if wide:
            papered(WIDE)
        papered(TALL)
        # (Fewer spares to start from: the tall line's own first, then with the wide line's about.)
        pictures += [_oanim.render_kept(960, 540, SCALE, 0.0, 0.0, fresh=True)[0] for _ in range(3)]

    def lower(picture):
        """Its half below the middle, with the tall line's most and none of the wide's (rows go down)."""
        return picture[960 * 270 * 4 :]

    assert sum(lower(pictures[0])[3::4]) > 255 * 1000, "the tall line drawn"
    for i, picture in enumerate(pictures[1:]):
        count, most = apart(lower(pictures[0]), lower(picture))
        assert count == 0, (i, "a line through its paper drawn in an image of another size differs", count, most)
    # With one bigger spare only (the big face's): the line takes it, and its paper an image of the size asked for.
    RING = [(x, y) for x, y in ([(-1.0 + 0.1 * i, -0.75) for i in range(20)] + [(1.0, -0.75 + 0.1 * i) for i in range(15)] +
                                [(1.0 - 0.1 * i, 0.75) for i in range(20)] + [(-1.0, 0.75 - 0.1 * i) for i in range(13)])]
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    face("big", 1.5)
    _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True)
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    papered(RING)
    was = _oanim.sized_line_images()
    shared = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True)[0]
    now = _oanim.sized_line_images()
    taken = (now[0] - was[0], now[1] - was[1])
    _oanim.sized_line_images(False)
    exact = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True)[0]
    _oanim.sized_line_images(True)
    count, most = apart(shared, exact)
    assert any(exact) and count == 0, ("a line through its paper, one image a bigger spare, differs", count, most)
    print("zoom images reused: a line through its paper in images of two sizes ok, taken and made", taken)

    # --- 1. A zoomed-out line's image, loose. A face panned out past the view's corner in steps (the view reaches 32
    # by 24 from its middle at this zoom), a quarter of it left in view at the end: its line's part in view, and its
    # image, another size each step.
    VIEWS = [(27.0 + i * 0.3125, 20.0 + i * 0.25) for i in range(17)]

    def panned(renderer):
        """The view panned in steps; how many line images taken and made new."""
        taken, new = _oanim.sized_line_images()
        for (x, y) in VIEWS:
            _oanim.render_kept(W, H, ZOOM, x, y, renderer=renderer)
        now = _oanim.sized_line_images()
        return now[0] - taken, now[1] - new

    _oanim.sized_line_images(False)
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    square("face", -4.0, 4.0, -3.0, 3.0, (0.9, 0.8, 0.7, 1.0))
    taken, new = panned(61)
    assert taken >= len(VIEWS), ("the line painted in an image of its engine's pixels (zoomed out)", taken)
    assert new >= 5, ("exact images made at each new size", new)
    print("zoom images reused: line images exact,", taken, "taken,", new, "made")
    # (A bigger face, so the first pass's spares don't serve it.)
    _oanim.sized_line_images(True)
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    square("face", -4.5, 4.5, -3.4, 3.4, (0.9, 0.8, 0.7, 1.0))
    first = _oanim.render_kept(W, H, ZOOM, *VIEWS[0], fresh=True)[0]
    taken, new = panned(62)
    assert taken >= len(VIEWS), ("the line painted in an image of its engine's pixels (zoomed out)", taken)
    assert new <= 1, ("line images made as the view panned", new)
    print("zoom images reused: line images loose,", taken, "taken,", new, "made")
    # The first view again, in whatever spare serves it now, and in an exact image: the same picture.
    again = _oanim.render_kept(W, H, ZOOM, *VIEWS[0], fresh=True)[0]
    count, most = apart(first, again)
    assert count == 0, ("drawn in another image, the picture differs", count, most)
    _oanim.sized_line_images(False)
    exact = _oanim.render_kept(W, H, ZOOM, *VIEWS[0], fresh=True)[0]
    _oanim.sized_line_images(True)
    count, most = apart(first, exact)
    assert count == 0, ("a loose image and an exact one draw it differently", count, most)
    # Panned back in a renderer of its own: its first line image a bigger spare (the line's part in view small), then
    # all of the face's line in that image again: drawn in all of the spare it took, not cut to its first size.
    _oanim.render_kept(W, H, ZOOM, *VIEWS[0], fresh=True)
    _oanim.render_kept(W, H, ZOOM, *VIEWS[-1], renderer=63)
    back = _oanim.render_kept(W, H, ZOOM, *VIEWS[0], renderer=63)[0]
    count, most = apart(first, back)
    assert count == 0, ("drawn again in the spare it took, the picture differs", count, most)

    # --- 2. Small lines' images (each line's box, under TARGET_STEP) taken again from the spares of their own kind.
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    for i in range(5):
        square("s%d" % i, -1.0 + i * 0.5, i * 0.5, -1.0, i * 0.3, (0.2 * i, 0.5, 0.8, 1.0), line=0.1)
    pictures = {}
    for fit in (False, True):
        _oanim.gpu_spare_budget(fit_stored=fit)
        before, lines = made(), _oanim.placed_line_images()
        for k in range(6):
            pictures[fit, k] = _oanim.render_kept(W, H, 20.0, k * 0.05, 0.0, fresh=True)[0]
        assert _oanim.placed_line_images() - lines >= 6 * 5, ("each line in an image of its box", fit)
        new = made() - before
        if fit:
            assert new == 0, ("small lines' images made again with spares of their kind there", new)
        else:
            assert new >= 5, ("asked size: each render made its small lines' images anew", new)
        print("zoom images reused: small lines, fitted by", "size stored" if fit else "size asked,", new, "made")
    for k in range(6):
        count, most = apart(pictures[False, k], pictures[True, k])
        assert count == 0, (k, "small lines drawn in spares differ", count, most)

    # --- 3. Layer runs let go of when the view moves keep their images. (Runs form either side of a layer that changes
    # every render, drawn live: here a gradient filling the view, moved, under a faded square, as in test_canvas_rest.)
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    assert ops.layer.new_gradient(x1="-3", y1="-2", x2="3", y2="2") == {"FINISHED"}
    moving = layers.active
    art = square("art", -2.0, 2.0, -2.0, 2.0, (0.3, 0.8, 0.3, 1.0), line=False)
    art.opacity = 0.5
    views = [(0.0, 0.0)] * 5 + [(1.0, 0.5)] * 5 + [(0.0, 0.0)] * 5
    runs = {}
    for kept in (False, True):
        _oanim.run_images_kept(kept)
        renderer = 70 + int(kept)
        news = []
        for i, (x, y) in enumerate(views):
            moving.location_x = 0.01 * (i % 2)
            before = made()
            runs[kept, i] = _oanim.render_kept(W, H, 40.0, x, y, renderer=renderer)[0]
            news.append(made() - before)
        made_at_first_view = sum(news[:5])
        later = sum(news[5:])
        assert made_at_first_view > 0, ("layer runs' images made", kept, news)
        if kept:
            assert later == 0, ("runs' images made anew after the view moved", news)
        else:
            assert later > 0, ("freed as before: made anew at each view (the test sees runs' images)", news)
        print("zoom images reused: runs' images", "kept" if kept else "freed", news)
    for i in range(len(views)):
        count, most = apart(runs[False, i], runs[True, i])
        assert count == 0, (i, "drawn in runs' images taken again, the picture differs", count, most)
    print("zoom images reused: pictures the same")

    # --- 4. Deletes held while a view moves wait only up to a budget (gpu_device_gl.cc's DELETES_HELD_MOST_BYTES):
    # past it the oldest goes anyway, one a tidy. A camera canvas growing at each step lets go of its runs' images
    # (too small now), each deleted later. (A long zoom on a test rig with no rest: 72 of them, 4.4 GB, after 45 s.)
    import time

    def quiet():
        _oanim.gpu_deletes(tidy=True)
        time.sleep(1.1)
        n = 0
        while _oanim.gpu_deletes(tidy=True) > 0 and n < 500:
            time.sleep(0.02)
            n += 1
        assert _oanim.gpu_deletes() == 0, "all deleted once quiet"

    budget = _oanim.gpu_spare_budget()[3]
    assert budget > 0, "deletes held have a budget, by default"
    most = {}
    for waiting in (0, budget):
        _oanim.gpu_spare_budget(waiting=waiting)
        quiet()
        _oanim.gpu_deletes(hold=True)
        most[waiting] = 0
        for k in range(12):
            for i in range(3):
                moving.location_x = 0.01 * (i % 2)
                _oanim.render_kept(1200 + 150 * k, 900 + 110 * k, 40.0, 0.0, 0.0, renderer=80 + int(waiting > 0),
                                   roomy=True)
                # (Tidied after each render, as after every frame.)
                _oanim.gpu_deletes(hold=True, tidy=True)
                most[waiting] = max(most[waiting], _oanim.gpu_deletes_bytes() >> 20)
    _oanim.gpu_spare_budget(waiting=budget)
    quiet()
    assert most[0] > budget, ("no budget: the deletes waiting pile up (the test sees them)", most)
    # (Past it only by what one render let go of: a run's image and its depth-stencil, some 100 MB each here.)
    assert most[budget] <= budget + 200, ("held deletes past their budget", most)
    print("zoom images reused: held deletes", most)

    # --- 5. A render with drawings still standing in for others (their stamps not all on the GPU yet) lets its runs go
    # at its end (draw_layers_in_runs' `complete_`), keeping their images for the next runs as a view move does: the
    # next render at the view takes them again. Brushed boxes under the moving gradient, the GPU taking one drawing's
    # stamps a render (stamps_upload_most of a byte), so after a zoom several renders in a row stand in. (Zoomed in
    # past the document's pixels, where a zoom stamps the lines anew in the screen's.)
    quiet()
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    ps = 2.0 / oanim.data.document.height
    near, nearer = oanim.data.document.height * 0.8, oanim.data.document.height * 1.3
    for k in range(6):
        square("l%d" % k, -0.3 + 0.1 * k, -0.24 + 0.1 * k, -0.2, 0.2, (0.2, 0.3 + 0.1 * k, 0.8, 1.0), line=3.0 * ps)
    assert ops.layer.new_gradient(x1="-0.3", y1="-0.2", x2="0.3", y2="0.2") == {"FINISHED"}
    moving = layers.active
    art = square("art", -0.25, 0.25, -0.15, 0.15, (0.3, 0.8, 0.3, 1.0), line=False)
    art.opacity = 0.5
    most = _oanim.stamps_upload_most()
    made_after = {}
    for kept in (False, True):
        _oanim.run_images_kept(kept)
        renderer = 90 + int(kept)
        for i in range(4):
            moving.location_x = 0.001 * (i % 2)
            _oanim.render_kept(W, H, near, 0.0, 0.0, renderer=renderer)
        _oanim.stamps_upload_most(1)
        news, complete = [], []
        for i in range(5):
            moving.location_x = 0.001 * (i % 2)
            before = made()
            _oanim.render_kept(W, H, nearer, 0.0, 0.0, renderer=renderer)
            news.append(made() - before)
            complete.append(_oanim.render_kept_state(renderer)[1])
        _oanim.stamps_upload_most(most)
        # (The first two at the new zoom draw everything as it is; from the third, runs, while still standing in.)
        assert not any(complete[2:4]), ("renders standing in for drawings whose stamps aren't up yet", complete)
        made_after[kept] = sum(news[3:])
        print("zoom images reused: standing in, runs' images", "kept" if kept else "freed", news, complete)
    assert made_after[False] > 0, ("freed: the next runs make theirs anew (the test sees them)", made_after)
    assert made_after[True] == 0, ("a render standing in lets its runs' images go", made_after)

    # --- 6. Runs' images let go of and not taken again by the next runs (fewer of them now) go. A box under the moving
    # gradient and one over it: two runs. The view pans (both let go of); then, the box over hidden, one run of the
    # other two: one image taken again, the other not, which goes (its delete held, and counted, as while a view
    # moves). Kept idle instead, it would be held on to for as long as the runs stay fewer.
    quiet()
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    low = square("low", -2.0, 0.0, -2.0, 2.0, (0.8, 0.3, 0.3, 1.0), line=False)
    low.opacity = 0.5
    assert ops.layer.new_gradient(x1="-3", y1="-2", x2="3", y2="2") == {"FINISHED"}
    moving = layers.active
    high = square("high", 0.0, 2.0, -2.0, 2.0, (0.3, 0.8, 0.3, 1.0), line=False)
    high.opacity = 0.5
    news, run_bytes, went = [], 0, 0
    # (The view, where the gradient is, and whether the box over it shows.)
    for i, (x, y, at, shown) in enumerate([(0.0, 0.0, 0.01, True), (0.0, 0.0, 0.0, True), (0.0, 0.0, 0.01, True),
                                           (0.0, 0.0, 0.0, True), (1.0, 0.5, 0.01, True), (1.0, 0.5, 0.01, False)]):
        moving.location_x = at
        high.visible = shown
        if i == 5:
            _oanim.gpu_deletes(hold=True)
        before, held, waiting = made(), _oanim.gpu_memory()["multisampled targets"][0], _oanim.gpu_deletes_bytes()
        _oanim.render_kept(W, H, 40.0, x, y, renderer=92)
        news.append(made() - before)
        if i == 2:
            run_bytes = (_oanim.gpu_memory()["multisampled targets"][0] - held) // 2
        if i == 5:
            went = _oanim.gpu_deletes_bytes() - waiting
    high.visible = True
    quiet()
    assert news[2] == 2 and run_bytes > 0, ("two runs' images made", news, run_bytes)
    assert news[4] == 0 and news[5] == 0, ("let go of at the pan, one taken again", news)
    assert went >= run_bytes, ("the image the one run didn't take goes", went, run_bytes)
    print("zoom images reused: runs' images not taken go", news, went >> 20, "MB")
_oanim.sized_line_images(True)
_oanim.gpu_spare_budget(fit_stored=True)
_oanim.run_images_kept(True)
print("zoom images reused ok")
