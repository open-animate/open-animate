"""Viewport Shading's Detail: Dynamic draws as sharp as the zoom shows, and zoomed out past the camera's pixels (by more
than a zoom step) just as Camera detail at High Quality; Camera never sharper than the camera's pixels.
Zoomed in past them, the viewport renders an image at the camera's pixels per document unit, its pixel grid the
render's (the camera frame's corner on a pixel corner, wherever the view is), covering the view, and shows it
magnified. Zoomed out, the camera's pixels halved as often as the view needs, no finer.

Run with:  OpenAnimate --background --python tests/test_camera_detail.py
"""
import math

import _oanim
import oanim

doc = oanim.data.document
W, H = 1200, 800
# At camera zoom 1 the frame is 2 units tall: 1080 pixels over 2 units.
DENSITY = doc.height / 2.0
ASPECT = doc.width / doc.height
CORNER = (-ASPECT, -1.0)


def plan(zoom, cx=0.0, cy=0.0):
    camera, w, h, t = _oanim.viewport_detail_image(W, H, zoom, cx, cy)
    return camera, w, h, t


def to_image(t, p):
    a, b, c, d, tx, ty = t
    return (a * p[0] + c * p[1] + tx, b * p[0] + d * p[1] + ty)


def view_to_document(zoom, cx, cy, x, y):
    return ((x - W * 0.5) / zoom + cx, (y - H * 0.5) / zoom + cy)


assert oanim.wm.shading()["mode"] == "SOLID", "Solid (Dynamic) in a new project"
assert plan(DENSITY * 4) == (False, W, H, (DENSITY * 4, 0.0, 0.0, DENSITY * 4, W * 0.5, H * 0.5)), \
    "Dynamic: the view's own size and mapping at any zoom"

# Dynamic zoomed out past the camera's pixels by more than a zoom step (2^(1/8)): drawn as Camera detail at High
# Quality, whatever Camera's quality is set to, so it looks just as High Quality does (as a canvas zoomed
# out); at the camera's pixels, or a step out from them, still the view's own.
STEP = 2.0 ** 0.125
for quality in ("FAST", "DEFAULT", "HIGH"):
    oanim.wm.set_shading("camera_quality", quality)
    for zoom in (DENSITY, DENSITY / STEP * 1.001, DENSITY * 4):
        assert plan(zoom)[0] is False, ("Dynamic at or a step from the camera's pixels: its own", quality, zoom)
        assert _oanim.viewport_camera_quality(W, H, zoom, 0.0, 0.0) == quality, (quality, zoom)
    for zoom, cx, cy in ((DENSITY / STEP * 0.999, 0.0, 0.0), (DENSITY * 0.5, 0.3, 0.1), (DENSITY * 0.05, -1.0, 2.0)):
        dynamic = plan(zoom, cx, cy)
        dynamic_canvas = _oanim.viewport_canvas_plan(W, H, zoom, cx, cy, None)
        assert dynamic[0], ("Dynamic zoomed out: the camera's pixels", quality, zoom)
        assert _oanim.viewport_camera_quality(W, H, zoom, cx, cy) == "HIGH", ("shown as High Quality", quality, zoom)
        oanim.wm.set_shading("camera_detail", True)
        oanim.wm.set_shading("camera_quality", "HIGH")
        assert plan(zoom, cx, cy) == dynamic, ("the image Camera High renders", quality, zoom)
        assert _oanim.viewport_canvas_plan(W, H, zoom, cx, cy, None) == dynamic_canvas, ("and its canvas", zoom)
        oanim.wm.set_shading("camera_detail", False)
        oanim.wm.set_shading("camera_quality", quality)
oanim.wm.set_shading("camera_quality", "DEFAULT")

oanim.wm.set_shading("camera_detail", True)
# Zoomed out, the camera's pixels halved as often as they stay at least as sharp as the view (a picture's smaller
# copies): between one and two of them to a view pixel.
for zoom in (DENSITY, DENSITY * 0.9, DENSITY * 0.5, DENSITY * 0.3, DENSITY * 0.05):
    camera, w, h, t = plan(zoom)
    density = math.hypot(t[0], t[1])
    assert camera and zoom * 0.999 <= density < zoom * 2.0, ("zoomed out, a level as sharp as the view", zoom, density)
    level = math.log2(DENSITY / density)
    assert abs(level - round(level)) < 1e-4, ("the camera's pixels halved", zoom, density)

for zoom, cx, cy in ((DENSITY * 4, 0.0, 0.0), (DENSITY * 3.7, 0.123, -0.456), (DENSITY * 16, -1.5, 0.8),
                     (DENSITY * 1.3, 2.0, 2.0)):
    camera, w, h, t = plan(zoom, cx, cy)
    assert camera, ("zoomed in past the camera's pixels", zoom)
    assert abs(math.hypot(t[0], t[1]) - DENSITY) < 1e-3 * DENSITY, ("the camera's pixels per unit", zoom, t)
    s = DENSITY / zoom
    assert math.ceil(W * s) + 2 <= w <= math.ceil(W * s) + 3 and math.ceil(H * s) + 2 <= h <= math.ceil(H * s) + 3, \
        ("as big as the view needs, and a pixel", w, h)
    # The render's grid: the camera frame's corner falls on a pixel corner.
    x, y = to_image(t, CORNER)
    assert abs(x - round(x)) < 1e-2 and abs(y - round(y)) < 1e-2, ("the frame's corner on a pixel corner", x, y)
    # The whole view is inside the image.
    for vx, vy in ((0, 0), (W, 0), (0, H), (W, H)):
        ix, iy = to_image(t, view_to_document(zoom, cx, cy, vx, vy))
        assert -1e-3 <= ix <= w + 1e-3 and -1e-3 <= iy <= h + 1e-3, ("the view covered", (vx, vy), (ix, iy), (w, h))

# A pan by part of a camera pixel moves the image by whole pixels or not at all: its pixels stay put on the document.
zoom = DENSITY * 5
_, _, _, t0 = plan(zoom, 0.1, 0.2)
for step in (0.3, 1.7, 2.25, 10.6):
    _, _, _, t1 = plan(zoom, 0.1 + step / DENSITY, 0.2 - step / DENSITY)
    dx, dy = t1[4] - t0[4], t1[5] - t0[5]
    assert abs(dx - round(dx)) < 1e-2 and abs(dy - round(dy)) < 1e-2, ("a pan moves the pixels whole", step, dx, dy)

# A zoomed camera has more pixels per unit.
oanim.data.camera.zoom = 2.0
camera, w, h, t = plan(DENSITY * 1.5)
assert abs(math.hypot(t[0], t[1]) - DENSITY * 2) < 1e-3 * DENSITY, \
    ("the camera zoomed in twice: 1.5 times its old pixels is still under its new ones", t)
camera, w, h, t = plan(DENSITY * 3)
assert camera and abs(t[0] - DENSITY * 2) < 1e-3 * DENSITY, t
oanim.data.camera.zoom = 1.0


# A line still being drawn is rendered on the canvas's pixels: the camera's when the canvas shows them, so it looks
# while drawn as it will once the pen lifts.
def compose(m, n):
    a, b, c, d, tx, ty = m
    p = to_image(m, (n[4], n[5]))
    return (a * n[0] + c * n[1], b * n[0] + d * n[1], a * n[2] + c * n[3], b * n[2] + d * n[3], p[0], p[1])


def close(m, n, tol):
    return all(abs(x - y) <= tol * max(1.0, abs(y)) for x, y in zip(m, n))


# The canvas: Camera draws the camera frame and a quarter of it around, and the view, at once (as a painting app's
# canvas), and shows that same picture while zooming and panning, so a zoom draws nothing anew.
canvas = _oanim.viewport_canvas_plan
FRAME = [(-ASPECT, -1.0), (ASPECT, -1.0), (-ASPECT, 1.0), (ASPECT, 1.0)]


def covers(p, places, tol=1e-2):
    camera, level, w, h, t = p[:5]
    for q in places:
        x, y = to_image(t, q)
        if not (-tol <= x <= w + tol and -tol <= y <= h + tol):
            return False
    return True


def view_places(zoom, cx, cy):
    return [view_to_document(zoom, cx, cy, vx, vy) for vx, vy in ((0, 0), (W, 0), (0, H), (W, H))]


oanim.wm.set_shading("camera_detail", False)
assert canvas(W, H, DENSITY * 2, 0.0, 0.0) == \
    (False, 0, W, H, (DENSITY * 2, 0.0, 0.0, DENSITY * 2, W * 0.5, H * 0.5), False), \
    "Dynamic: the view's own pixels"
oanim.wm.set_shading("camera_detail", True)
fit = DENSITY * 0.6
p = canvas(W, H, fit, 0.0, 0.0)
assert p[0] and p[1] == 0 and abs(math.hypot(p[4][0], p[4][1]) - DENSITY) < 1e-3 * DENSITY, ("the camera's pixels", p)
grown = [(x * 1.5, y * 1.5) for x, y in FRAME]
assert covers(p, grown) and covers(p, view_places(fit, 0.0, 0.0)), ("the frame, a margin and the view", p)
x, y = to_image(p[4], CORNER)
assert abs(x - round(x)) < 1e-2 and abs(y - round(y)) < 1e-2, ("on the render's grid", x, y)
assert p[2] * p[3] <= 4096 * 4096, p

# Zooming in, then panning around inside it, then out again to where it started: the same picture throughout.
first = p
for zoom, cx, cy in ((fit * 1.3, 0.1, 0.0), (DENSITY * 3, 0.4, 0.2), (DENSITY * 20, -1.1, 0.7), (DENSITY * 20, 1.2, -0.6),
                     (DENSITY * 0.7, 0.05, -0.02), (fit, 0.0, 0.0)):
    p = canvas(W, H, zoom, cx, cy, p)
    assert p == first, ("zooming and panning over the picture draw nothing anew", zoom, cx, cy, p, first)

# A picture made reaching past the frame's margin (the view panned right) is kept while zooming in to the middle,
# where a new one would be only the frame and its margin.
wide = canvas(W, H, fit, 1.5, 0.0)
assert wide != first and covers(wide, view_places(fit, 1.5, 0.0)), wide
assert canvas(W, H, DENSITY * 2, 0.0, 0.0, wide) == wide, "kept, not drawn anew"

# Zoomed out past half the camera's pixels (by more than CANVAS_LEVEL_SNAP, 1.2): drawn anew at half of them, as the
# view shows them (the picture before, finer than the view, would keep its pixels for nothing).
lod = _oanim.viewport_canvas_lod
assert first[2] % 2 == 0 and first[3] % 2 == 0, ("halves exactly once", first)
half = canvas(W, H, DENSITY * 0.4, 0.0, 0.0, first)
assert half != first and half[1] == 1 and covers(half, grown), ("zoomed out: at the view's level", half)
# Only just past it (within 1.2 of the boundary): the level kept, shown halved, so a zoom back and forth over a
# boundary doesn't make a new canvas at every rest. Back in a step from half, the half kept only where High Quality's
# is twice as sharp as the view anyway (a little coarser than it asks for); otherwise drawn anew at the finer level.
assert canvas(W, H, DENSITY * 0.45, 0.0, 0.0, first) == first, "a step past half: the level kept"
assert lod(DENSITY * 0.45, first) == 1, "shown halved"
assert canvas(W, H, DENSITY * 0.55, 0.0, 0.0, half)[1] == 0, "a step in from half: the finer level (Default)"
oanim.wm.set_shading("camera_quality", "HIGH")
high_half = canvas(W, H, DENSITY * 0.22, 0.0, 0.0, None)
assert high_half[1] == 1, high_half
assert canvas(W, H, DENSITY * 0.27, 0.0, 0.0, high_half) == high_half, "High Quality: a step in from half keeps it"
assert canvas(W, H, DENSITY * 0.32, 0.0, 0.0, high_half)[1] == 0, "High Quality: further in, the finer level"
oanim.wm.set_shading("camera_quality", "DEFAULT")
assert lod(DENSITY * 0.45, first) == 1 and lod(fit, first) == 0 and lod(DENSITY * 9, first) == 0, \
    ("shown halved once zoomed out past half, as it is zoomed in", lod(DENSITY * 0.45, first))
# Past what its halves reach (a picture not a multiple of 4 pixels halves only once): the next level, drawn once, and
# kept again.
assert first[2] % 4 != 0 or first[3] % 4 != 0, first
out = canvas(W, H, DENSITY * 0.2, 0.0, 0.0, first)
assert out[0] and out[1] == 2 and out != first and covers(out, view_places(DENSITY * 0.2, 0.0, 0.0)), out
assert canvas(W, H, DENSITY * 0.2, 0.1, 0.0, out) == out, "the same level and still covered: kept"
# A view past the frame's margin, zoomed in past the camera's pixels: its picture has a margin of its own, so panning
# on away from the frame, a step a frame, keeps it (not drawn anew each step, the picture stopping at the view's edge).
z = DENSITY * 4
outside = canvas(W, H, z, 3.0, 0.0)
assert covers(outside, view_places(z, 3.0, 0.0)) and covers(outside, grown), outside
kept = outside
for i in range(1, 21):
    kept = canvas(W, H, z, 3.0 + i * 3.0 / z, 0.0, kept)
assert kept == outside, ("panning away from the frame keeps the picture", kept, outside)
assert covers(outside, view_places(z * 1.0, 3.0 + 0.25 * W / z, 0.0)), "a quarter of the view to spare"
# Panned past what was drawn: drawn anew, around the view.
away = canvas(W, H, DENSITY * 4, 9.0, 0.0, first)
assert away != first and covers(away, view_places(DENSITY * 4, 9.0, 0.0)), away
# The camera moved by part of a pixel: its grid moved, drawn anew.
oanim.data.camera.location_x = 0.3 / DENSITY
moved = canvas(W, H, fit, 0.0, 0.0, first)
assert moved != first, "the camera moved: the picture is drawn anew"
x, y = to_image(moved[4], (CORNER[0] + 0.3 / DENSITY, CORNER[1]))
assert abs(x - round(x)) < 1e-2, ("on the moved camera's grid", x)
oanim.data.camera.location_x = 0.0
# Too big a picture (an 8K camera: its frame and margin 11520 pixels wide): the view and a quarter of it around.
size = (doc.width, doc.height)
doc.width, doc.height = 7680, 4320
big_density = doc.height / 2.0
big = canvas(W, H, big_density * 3, 0.0, 0.0)
assert big[0] and big[1] == 0 and big[2] * big[3] <= 4096 * 4096, big
assert covers(big, view_places(big_density * 3, 0.0, 0.0)) and not covers(big, grown), ("not the whole frame", big)
doc.width, doc.height = size

# --- With where everything is drawn known: the camera's pixels over the frame's margin and all
# of the drawing, made once and shown at every zoom and pan, zoomed out by its halves. -----------------------------------
DRAWN = (-2.4, -2.0, 4.7, 2.7)
drawn_corners = [(DRAWN[0], DRAWN[1]), (DRAWN[2], DRAWN[1]), (DRAWN[0], DRAWN[3]), (DRAWN[2], DRAWN[3])]
whole = canvas(W, H, fit, 0.0, 0.0, None, DRAWN)
assert whole[0] and whole[1] == 0, ("the camera's own pixels", whole)
# In whole steps of its halvings: it halves exactly as often as it is shown halved, zoomed out within its level.
steps = max(lod(DENSITY * z, whole) for z in (0.55, 0.3, 0.1))
assert steps >= 1 and whole[2] % (1 << steps) == 0 and whole[3] % (1 << steps) == 0, ("in whole steps", steps, whole)
assert covers(whole, grown) and covers(whole, drawn_corners), ("the frame's margin and everything drawn", whole)
x, y = to_image(whole[4], CORNER)
assert abs(x - round(x)) < 1e-2 and abs(y - round(y)) < 1e-2, ("on the render's grid", x, y)
kept = whole
for zoom, cx, cy in ((DENSITY * 30, 4.0, 2.0), (DENSITY * 0.55, 0.0, 0.0), (DENSITY * 0.6, 60.0, -40.0),
                     (DENSITY * 3, -3.0, 0.0), (fit, 1.0, 1.0)):
    kept = canvas(W, H, zoom, cx, cy, kept, DRAWN)
    assert kept == whole, ("any zoom within its level or pan over it draws nothing anew", zoom, cx, cy, kept)
# Zoomed out past a level: drawn anew at the view's level, no finer (a canvas finer than the view, the camera zoomed in,
# was 15 million pixels a view and filled the card), and that kept in turn.
for zoom, level in ((DENSITY * 0.4, 1), (DENSITY * 0.2, 2), (DENSITY * 0.03, 5)):
    out = canvas(W, H, zoom, 0.0, 0.0, whole, DRAWN)
    assert out[1] == level and out[5] and covers(out, grown) and covers(out, drawn_corners), (zoom, out)
    assert out[2] * out[3] < whole[2] * whole[3], ("fewer pixels", out, whole)
    assert canvas(W, H, zoom * 0.9, 1.0, -1.0, out, DRAWN) == out, ("kept at its level", zoom, out)
assert [lod(DENSITY * z, whole) for z in (4.0, 1.0, 0.45, 0.2, 0.1, 0.03)] == [0, 0, 1, 2, 3, 5], \
    "halved as often as the zoom out needs"
# A picture made while where things are drawn wasn't known (a layer drawn anywhere): made again once it is, though it
# still covers the view (kept, every zoom past it would draw anew).
blind = canvas(W, H, DENSITY * 0.45, 0.0, 0.0, None, None)
assert not blind[5] and canvas(W, H, DENSITY * 0.45, 0.0, 0.0, blind, None) == blind, blind
known = canvas(W, H, DENSITY * 0.45, 0.0, 0.0, blind, DRAWN)
assert known != blind and known == canvas(W, H, DENSITY * 0.45, 0.0, 0.0, None, DRAWN), "made knowing where it is drawn"
# Made while zoomed far out: the camera's pixels halved as the view needs (4 times), not the finest that fits.
far = canvas(W, H, DENSITY * 0.05, 0.0, 0.0, None, DRAWN)
assert far[1] == 4 and covers(far, drawn_corners) and far[2] * far[3] <= 512 * 512, ("as the view needs", far)
# Nothing drawn: the frame's margin; a view off it shows only the background.
empty = (1.0, 1.0, -1.0, -1.0)
bare = canvas(W, H, fit, 0.0, 0.0, None, empty)
assert bare[1] == 0 and covers(bare, grown), bare
assert canvas(W, H, DENSITY * 2, 30.0, 0.0, bare, empty) == bare, "a view of nothing keeps the picture"
# Drawn past the picture: made anew, covering it.
more = (-2.4, -2.0, 6.0, 2.7)
grew = canvas(W, H, DENSITY * 2, 5.5, 0.0, whole, more)
assert grew != whole and grew[1] == 0 and covers(grew, [(6.0, 2.7), (6.0, -2.0)]), grew
# Playing: what is drawn is where each frame has it, an arm reaching right on one frame and up on the next. The picture
# grows to hold both and is then kept, not made at a new size every frame (every picture the renderer keeps made again
# with it: at camera zoom 25 in Solid, frames of 0.7 to 1 second, most of it freeing and making images).
right, up = (-2.4, -2.0, 5.5, 2.7), (-2.4, -2.0, 4.7, 3.4)
playing = [whole]
for i in range(12):
    playing.append(canvas(W, H, DENSITY * 0.1, 0.0, 0.0, playing[-1], right if i % 2 == 0 else up))
assert len(set(playing[3:])) == 1, ("a moving drawing: the picture grows to hold it, then is kept",
                                    [(p[1], p[2], p[3]) for p in playing])
held = playing[-1]
assert held[1] == 3 and covers(held, [(5.5, 2.7), (4.7, 3.4), (-2.4, -2.0)]), ("both, at the view's level", held)
# Back where it started: still kept, not made smaller again.
assert canvas(W, H, DENSITY * 0.1, 0.0, 0.0, held, DRAWN) == held, "kept as the drawing goes back"
# Reaching much further: grown to hold that too, and kept as the drawing comes back.
wider = canvas(W, H, DENSITY * 0.1, 0.0, 0.0, held, (-20.0, -2.0, 20.0, 2.0))
assert wider[1] == 3 and covers(wider, [(-20.0, -2.0), (20.0, 2.0)]) and covers(wider, [(5.5, 2.7), (4.7, 3.4)]), wider
assert canvas(W, H, DENSITY * 0.1, 0.0, 0.0, wider, DRAWN) == wider, "kept as the drawing comes back"
# Too much to draw at the camera's pixels (40 units across, 21600 pixels): zoomed out, all of it at the view's level;
# zoomed in, the view and a margin at the camera's pixels (sharp where it is looked at).
spread = (-20.0, -2.0, 20.0, 2.0)
huge = canvas(W, H, DENSITY * 0.1, 0.0, 0.0, None, spread)
assert huge[1] == 3 and huge[2] <= 8192 and huge[2] * huge[3] <= 4096 * 4096, huge
assert covers(huge, [(-20.0, -2.0), (20.0, 2.0)]), huge
near = canvas(W, H, DENSITY * 2, 0.0, 0.0, huge, spread)
assert near[1] == 0 and covers(near, view_places(DENSITY * 2, 0.0, 0.0)), near
assert canvas(W, H, DENSITY * 2, 0.0, 30.0, near, spread) == near, "panned over nothing drawn: kept, nothing to draw"
# The wheel zooming five levels out and back over it: the picture kept the whole time it turns (each new level made at
# once cost a whole canvas a wheel step, 0.1 to 1.7 seconds on a big drawing), and drawn in full once, after it stops.
# It holds all that is drawn, so nothing is left blank.
frames, t, zoom = [], 0.0, DENSITY * 2.0
for i in range(80):
    frames.append((t, zoom, 0.0, 0.0))
    t += 0.04
    zoom = zoom / 2.0 ** 0.125 if i < 40 else zoom * 2.0 ** 0.125
for i in range(12):
    frames.append((t, zoom, 0.0, 0.0))
    t += 0.04
got = _oanim.viewport_canvas_frames(W, H, frames, DRAWN)
assert got[0] == "full" and "full" not in got[1:80], ("nothing made anew in full while the wheel turns", got)
assert set(got[1:80]) == {"kept"}, ("kept while the wheel turns", got[:80])
assert set(got[80:]) == {"kept"}, ("back where it started: the first picture still shown, nothing made", got[80:])

LAYER = (0.8, 0.3, -0.3, 0.8, 0.25, -0.1)
for camera_detail, zoom, cx, cy in ((False, DENSITY * 4, 0.0, 0.0), (True, DENSITY * 0.5, 0.3, 0.1),
                                    (True, DENSITY * 4, 0.0, 0.0), (True, DENSITY * 7.3, 0.123, -0.456)):
    oanim.wm.set_shading("camera_detail", camera_detail)
    camera, w, h, to_doc_image = plan(zoom, cx, cy)
    live, lw, lh, layer_to_image, image_to_view = _oanim.viewport_live_line_image(W, H, zoom, cx, cy, LAYER)
    case = (camera_detail, zoom)
    assert live == camera and (lw, lh) == (w, h), ("the live line on the canvas's pixels", case, live, lw, lh)
    assert close(layer_to_image, compose(to_doc_image, LAYER), 1e-4), ("placed as the canvas", case, layer_to_image)
    if live:
        # Its pixels shown where the line goes in the view.
        to_pixels = (zoom, 0.0, 0.0, zoom, W * 0.5 - cx * zoom, H * 0.5 - cy * zoom)
        assert close(compose(image_to_view, layer_to_image), compose(to_pixels, LAYER), 1e-3), \
            ("shown where it is drawn", case, image_to_view)
    else:
        assert image_to_view == (1.0, 0.0, 0.0, 1.0, 0.0, 0.0), case
# --- Zooming with the wheel: the picture is kept while the zoom goes on, past levels too, and drawn in full once, after
# it stops. (Judged by the picture's zoom, which changes only
# at a level, the zoom looked stopped a moment after each one and every drawing was made anew mid-zoom: on a card with
# brushed lines, frames of 0.7 to 0.95 seconds.) ----------------------------------------------------------------------
oanim.wm.set_shading("camera_detail", True)
frames, t, zoom = [], 0.0, DENSITY * 2.0
for i in range(40):
    # 25 frames a second, an eighth of a level each: magnified, then five levels out.
    frames.append((t, zoom, 0.0, 0.0))
    t += 0.04
    zoom /= 2.0 ** 0.125
turning = len(frames)
zoom = frames[-1][1]
for i in range(12):
    frames.append((t, zoom, 0.0, 0.0))
    t += 0.04
got = _oanim.viewport_canvas_frames(W, H, frames)
assert got[0] == "full", got[:3]
assert "full" not in got[1:turning], ("nothing made anew in full while the wheel turns", got[:turning])
# Kept while it covers the view; zoomed out past it, drawn again with the drawings made for another zoom standing in
# (blurry, never blank), a few times a level at most.
assert set(got[1:turning]) <= {"kept", "stand_in"}, ("never blank", got[:turning])
assert 1 <= got[1:turning].count("stand_in") <= 10, ("a few times a level", got[:turning])
assert got[1:4].count("stand_in") == 0, ("kept while it covers the view", got[:4])
after = got[turning:]
assert after.count("full") == 1 and set(after) <= {"kept", "stand_in", "full"}, ("drawn in full once it stops", after)
assert after.index("full") <= 4, ("soon after", after)
# --- The stand-in drawn ahead at rest (two levels coarser, what the view shows that much further out): a zoom out past
# the canvas shows it at once, the canvas's plan, and so the renderer's images, kept to the rest. Planned and drawn when
# the zoom went past, it remade the canvas's images at its size and every drawing for it on that frame, and again at the
# rest (a test rig, two frames of 40 to 70 ms each zoom out). Not knowing where everything is drawn (a media layer), it
# must still hold the view zoomed out: it held only the view's own margin, no more than the canvas.
frames, t, zoom = [], 0.0, DENSITY * 0.5
for i in range(10):
    frames.append((t, zoom, 0.0, 0.0))
    t += 0.1
turning = len(frames)
for i in range(16):
    # Two levels out, an eighth of a level a step, 25 a second.
    zoom /= 2.0 ** 0.125
    frames.append((t, zoom, 0.0, 0.0))
    t += 0.04
stopped = len(frames)
for i in range(10):
    frames.append((t, zoom, 0.0, 0.0))
    t += 0.04
for content in (None, DRAWN):
    warm = _oanim.viewport_canvas_frames(W, H, frames, content, sizes=True, warm=True)
    zoomed = [what for what, w, h in warm[turning:stopped]]
    # (Knowing where everything is drawn, the canvas holds it all: the zoom never goes past it.)
    assert ("warm" in zoomed or content) and "stand_in" not in zoomed and "full" not in zoomed,         ("the stand-in shown", content, zoomed)
    assert set(zoomed) <= {"kept", "warm"}, ("never blank", content, zoomed)
    assert {(w, h) for what, w, h in warm[:stopped]} == {warm[0][1:]}, ("the canvas's plan kept", content, warm[:stopped])
    assert [what for what, w, h in warm[stopped:]].count("full") == 1, ("drawn in full once it stops", warm[stopped:])
    cold = [what for what, w, h in _oanim.viewport_canvas_frames(W, H, frames, content, sizes=True)]
    assert "stand_in" in cold[turning:stopped] or content, ("none drawn ahead: planned when the zoom goes past", cold)
# A level out, at rest: the canvas keeps its size while it holds at least half the new one's pixels (its images kept).
frames = frames[:turning] + [(t + 0.04 * i, frames[turning - 1][1] / 2.0 ** (0.125 * min(i + 1, 8)), 0.0, 0.0)
                             for i in range(20)]
sized = _oanim.viewport_canvas_frames(W, H, frames, None, sizes=True, warm=True)
fulls = [(w, h) for what, w, h in sized if what == "full"]
assert len(fulls) == 2 and fulls[0] == fulls[1], ("a level out keeps the canvas's size", sized)
# The rule itself: the last canvas at another level, a little bigger (under twice the pixels), keeps its size; twice
# as big or more, the new one is made at its own.
p = canvas(W, H, DENSITY * 0.6, 0.0, 0.0, None, None)
for grow, kept in ((1.3, True), (1.6, False)):
    last = (True, p[1] + 1, int(p[2] * grow), int(p[3] * grow), p[4], False)
    q = canvas(W, H, DENSITY * 0.6, 0.0, 0.0, last, None)
    assert q[2:4] == (last[2:4] if kept else p[2:4]), ("the last size kept" if kept else "its own size", grow, p, q)
# Dynamic zoomed out: as Camera at High Quality, so the same frames.
oanim.wm.set_shading("camera_quality", "HIGH")
high = _oanim.viewport_canvas_frames(W, H, frames)
oanim.wm.set_shading("camera_detail", False)
got = _oanim.viewport_canvas_frames(W, H, frames)
# Zoomed in it draws each step; once a step past the camera's pixels it has switched (a new level drawn at once) and
# from there on zooms as Camera High, frame for frame.
crossed = next(i for i, f in enumerate(frames) if f[1] * STEP < DENSITY * 0.999) + 1
# Zoomed in, zooming out: the picture no longer covers the view, so each step is drawn.
assert got[1:crossed].count("kept") == 0 and "held" not in got[1:crossed], ("zoomed in, each step drawn", got[:crossed])
assert got[crossed + 1:] == high[crossed + 1:], ("Dynamic zoomed out zooms as Camera High", got, high)
oanim.wm.set_shading("camera_quality", "DEFAULT")
# Dynamic zoomed in, zooming out (three levels in, out to the camera's pixels): each step drawn, the picture before
# not covering the view.
frames, t, zoom = [], 0.0, DENSITY * 8.0
for i in range(24):
    frames.append((t, zoom, 0.0, 0.0))
    t += 0.04
    zoom /= 2.0 ** 0.125
turning = len(frames)
for i in range(12):
    frames.append((t, frames[-1][1], 0.0, 0.0))
    t += 0.04
got = _oanim.viewport_canvas_frames(W, H, frames)
assert got[1:turning].count("kept") == 0 and "held" not in got[1:turning] and got[turning:].count("full") == 1, got
# Zooming in there: the picture moved and scaled while it covers the view (each step drawn stamped every brushed line
# again: a Watery ink line, 300 to 600 ms a step), and drawn once in full after the zoom stops. Toward a place off the
# middle too: the picture still covers the view.
for cx, cy in ((0.0, 0.0), (0.4, -0.2)):
    frames, t, zoom = [], 0.0, DENSITY * 2.0
    for i in range(24):
        frames.append((t, zoom, cx * (1.0 - 2.0 * DENSITY / zoom), cy * (1.0 - 2.0 * DENSITY / zoom)))
        t += 0.04
        zoom *= 2.0 ** 0.125
    turning = len(frames)
    for i in range(12):
        frames.append((t, frames[-1][1], frames[-1][2], frames[-1][3]))
        t += 0.04
    got = _oanim.viewport_canvas_frames(W, H, frames)
    assert got[0] == "full" and set(got[1:turning]) == {"held"}, ("held while zooming in", got[:turning])
    after = got[turning:]
    assert after.count("full") == 1 and after.index("full") <= 4 and set(after) <= {"held", "kept", "full"}, after
# --- Never a canvas over 4096 x 4096 pixels: where even the view alone would be (High Quality, twice as sharp as the
# view, zoomed out near the next level, the camera zoomed in), the next level up, still as sharp as the view, and kept
# from there. (A test rig at camera zoom 4.65: the view alone grew to 6114 x 3321, made again at each wheel step out,
# 0.4 to 1.7 seconds a step.)
oanim.wm.set_shading("camera_detail", True)
oanim.wm.set_shading("camera_quality", "HIGH")
doc.frame_current = 0
oanim.data.camera.zoom = 4.65
VW, VH = 1593, 865
density = doc.height / 2.0 * 4.65
drawn_here = (-1.3, -1.2, 1.3, 1.2)  # too much for one canvas at the camera's pixels, enough at half of them
plans, zoom, last = [], density * 0.8, None
while zoom > density / 8:
    last = canvas(VW, VH, zoom, 0.0, 0.0, last, drawn_here)
    plans.append((zoom, last))
    zoom /= 2.0 ** 0.2
assert all(p[2] * p[3] <= 4096 * 4096 and p[2] <= 8192 and p[3] <= 8192 for z, p in plans),     [(round(z), p[1], p[2], p[3]) for z, p in plans]
for z, p in plans:
    # At least as sharp as the view: the canvas's pixels per unit no fewer than the view's.
    assert math.hypot(p[4][0], p[4][1]) >= z * 0.999, ("as sharp as the view", round(z), p[1])
# From the first canvas holding all of the drawing on: one made a level.
first_whole = next(i for i, (z, p) in enumerate(plans) if p[5] and p[1] >= 1 and p[2] * p[3] < 4096 * 4096 and
                   covers(p, [(-1.3, -1.2), (1.3, 1.2)]))
levels = [p[1] for z, p in plans[first_whole:]]
made = [i for i in range(first_whole + 1, len(plans)) if plans[i][1] != plans[i - 1][1]]
assert len(made) <= len(set(levels)) - 1, ("one canvas a level", [(round(plans[i][0]), plans[i][1][1:4]) for i in made])
oanim.data.camera.zoom = 1.0
oanim.wm.set_shading("camera_quality", "DEFAULT")
# --- An animated camera playing in Solid: the picture keeps its pixel grid while it covers the view, each frame drawn on
# it, and goes onto the camera's own once the camera stops. (On the camera's grid, moving every frame, the picture and
# every drawing's were made anew each frame: a test rig at 240 ms a frame against 17 with the camera still.) Rendered
# keeps the camera's grid every frame.
oanim.wm.set_shading("camera_detail", True)
frames, cameras, t = [], [], 0.0
for i in range(60):
    # 24 frames a second, the camera sliding about half a picture pixel a frame for two seconds, then still.
    frames.append((t, DENSITY * 0.5, 0.0, 0.0))
    cameras.append(0.002 * min(i, 47))
    t += 1.0 / 24.0
solid = _oanim.viewport_canvas_frames(W, H, frames, DRAWN, cameras, True)
assert solid[0] == "full" and set(solid[1:48]) == {"kept"}, ("Solid: the grid held while the camera moves", solid)
assert solid[48:].count("full") == 1 and solid.index("full", 1) <= 48 + 5, ("onto the camera's grid once it stops", solid)
rendered = _oanim.viewport_canvas_frames(W, H, frames, DRAWN, cameras, False)
assert rendered[1:48].count("full") >= 40, ("Rendered: on the camera's grid every frame", rendered)
# Looked through as it moves far (the view following it), past what the picture holds: planned anew, not left blank.
far_x = [x * 60.0 for x in cameras]
far = _oanim.viewport_canvas_frames(W, H, [(f[0], f[1], x, 0.0) for f, x in zip(frames, far_x)], None, far_x, True)
assert "blank" not in far and 1 <= far[1:48].count("full") <= 12, far
# --- A camera moving a little each frame (Rendered, on the camera's grid every frame): the canvas keeps its size. The
# frame's margin landed a pixel wider or narrower each step (3812 then 3811 pixels wide), and every image the renderer
# keeps at the canvas's size was made again for it, 0.2 to 0.7 seconds a step with the card full.
# (At 0.8 of the camera's pixels the frame's margin and the view's quarter make it, at 0.5 the frame's margin alone.)
for zoom_share in (0.5, 0.8):
    frames, cameras, t = [], [], 0.0
    for i in range(40):
        frames.append((t, DENSITY * zoom_share, 0.0, 0.0))
        cameras.append(0.0013 * i)
        t += 1.0
    steps = _oanim.viewport_canvas_frames(W, H, frames, None, cameras, False, sizes=True)
    assert [what for what, w, h in steps[1:]].count("full") >= 30, ("planned anew as the camera moves", steps)
    # (It may grow once, a pixel, and then holds: a size only grows while it stays a step of its halvings near.)
    changes = [i for i in range(1, len(steps)) if steps[i][1:] != steps[i - 1][1:]]
    assert len(changes) <= 1, ("one size as the camera moves", zoom_share, [steps[i] for i in changes])
# --- Three Solid views as the camera stops: one a frame goes onto the camera's grid, the others keep their pictures as
# they are meanwhile ("waiting"). All at once, each working every drawing out for its new pixels and drawing it whole,
# was one frame of 60 to 250 ms in a test rig's four views.
frames, cameras, t = [], [], 0.0
for i in range(60):
    frames.append((t, DENSITY * 0.5, 0.0, 0.0))
    cameras.append(0.002 * min(i, 47))
    t += 1.0 / 24.0
views = _oanim.viewport_canvas_frames(W, H, frames, DRAWN, cameras, True, views=3)
assert views[0] == ["full"] * 3, views[0]
assert all(row == ["kept"] * 3 for row in views[1:48]), ("held while the camera moves", views[1:48])
turns = [(i, row.index("full")) for i, row in enumerate(views) if i > 0 and "full" in row]
assert [row.count("full") for row in views[48:]] and max(row.count("full") for row in views[48:]) == 1,     ("one view a frame at the stop", views[48:])
assert sorted(v for i, v in turns) == [0, 1, 2] and turns[-1][0] - turns[0][0] == 2, ("each view in turn", turns)
assert any("waiting" in row for row in views[48:]), ("the others kept while they wait", views[48:])
assert all(row == ["kept"] * 3 for row in views[turns[-1][0] + 1:]), ("then all at rest", views[turns[-1][0] + 1:])
# Rendered, the camera moving: every view on the camera's grid every frame (no rest, nothing waits).
moving = _oanim.viewport_canvas_frames(W, H, frames, DRAWN, cameras, False, views=3)
assert all(row == ["full"] * 3 for row in moving[1:40]), ("Rendered: every view each frame", moving[1:40])
print("camera detail ok")
