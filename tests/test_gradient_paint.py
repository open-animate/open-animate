"""A gradient layer drawn by a paint shader: each pixel's colour worked out on the GPU, no picture made. A Linear
gradient on a bent path reads its place along the path from a grid worked out first (a compute pass, points 4 to 8
pixels apart), a Radial one works it out per pixel. Held to the CPU's twin (gradient_image, the same grid and the same
dither) and to the exact colours (gradient_sample).

Background runs have no GL: there this only says it was skipped. Run it in a window (a private copy, over remote
control) for the real check:
    OpenAnimate --python tests/test_gradient_paint.py   (or run_python over remote control)
"""

import oanim
from oanim import _oanim

ops = oanim.ops
W, H = 480, 270
ZOOM = H / 2.0  # the camera frame, 2 units tall, fills the render


def scene(**kw):
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    assert abs(doc.width / doc.height - W / H) < 1e-6, (doc.width, doc.height)
    args = dict(x1="-1.2", y1="-0.5", x2="1.2", y2="-0.5", color1="#1a3d8f", color2="#ffd27a")
    args.update(kw)
    assert ops.layer.new_gradient(**args) == {'FINISHED'}
    return doc, oanim.data.layers.active


def render(zoom=ZOOM, cx=0.0, cy=0.0, fresh=True):
    got = _oanim.render_kept(W, H, zoom, cx, cy, fresh=fresh, touch=not fresh)
    return None if got is None else got[0]


def against_twin(g, what):
    """The render against the CPU's picture (both rows from the top): within 2 of 255 everywhere, and
    the same byte for nearly every pixel (a dither of its own, or none, would differ at most of them)."""
    shot = render()
    twin = g.gradient_image(W, H)
    worst, same = 0, 0
    for j in range(H):
        a = j * W * 4
        b = a
        row_r, row_t = shot[a:a + W * 4], twin[b:b + W * 4]
        if row_r == row_t:
            same += W
            continue
        for i in range(W):
            o = i * 4
            d = max(abs(row_r[o + k] - row_t[o + k]) for k in range(4))
            worst = max(worst, d)
            same += d == 0
    share = same / (W * H)
    assert worst <= 2, (what, "within 2 of the CPU's picture", worst)
    assert share >= 0.95, (what, "the same bytes as the CPU's picture", share)
    return shot


def against_exact(g, shot, zoom=ZOOM, cx=0.0, cy=0.0, eps=0.02):
    """Pixels of a render against the exact colours there (its premultiplied bytes; every stop opaque here)."""
    worst = 0.0
    for j in range(5, H, 23):
        for i in range(7, W, 31):
            x = (i + 0.5 - W / 2) / zoom + cx
            y = cy - (j + 0.5 - H / 2) / zoom  # rows top first
            if abs(x) > W / H - 1.0 / zoom or abs(y) > 1.0 - 1.0 / zoom:
                continue  # outside the camera frame, which the gradient fills
            c = g.gradient_sample(x, y)["color"]
            o = (j * W + i) * 4
            worst = max(worst, max(abs(shot[o + k] / 255 - c[k]) for k in range(3)))
    assert worst < eps, ("as the exact colours", worst)
    return worst


def twin_against_exact(g):
    """The CPU's picture (the grid, read between its points) against the exact colours: how near the grid lies."""
    img = g.gradient_image(W, H)
    aspect = W / H
    worst = 0.0
    for j in range(3, H, 11):
        for i in range(4, W, 13):
            x, y = (2 * (i + 0.5) / W - 1) * aspect, 1 - 2 * (j + 0.5) / H
            c = g.gradient_sample(x, y)["color"]
            o = (j * W + i) * 4
            worst = max(worst, max(abs(img[o + k] / 255 - c[k]) for k in range(3)))
    return worst


ops.wm.read_homefile(confirmed="1")
if _oanim.render_kept(W, H, ZOOM, 0.0, 0.0) is None:
    print("gradient paint: no OpenGL here, skipped")
else:
    # --- A Linear gradient on a tight bend: the grid's colours, as the CPU's, near the exact ones -----------------
    doc, g = scene()
    g.place_handle(0, 0, "OUT", (-1.2, 1.4))
    g.place_handle(0, 1, "IN", (1.2, 1.4))
    assert ops.gradient.stop_add() == {'FINISHED'}
    assert ops.gradient.stop_set(stop="1", color="#d0306a") == {'FINISHED'}
    made = _oanim.gradient_images_made()
    shot = against_twin(g, "bent Linear")
    assert _oanim.gradient_images_made() == made, "no picture made"
    near = twin_against_exact(g)
    # The grid's points 4 to 8 pixels apart lie within about 1/255 of the exact colours here; 8 times as far apart
    # they don't.
    assert near < 0.012, ("the grid lies near the exact colours", near)
    against_exact(g, shot)
    # Zoomed in on one side, the frame partly out of the view: the grid covers what shows, finer.
    for zoom, cx, cy in ((ZOOM * 3.0, 0.9, 0.2), (ZOOM * 7.5, -0.4, 0.55), (ZOOM * 0.6, 0.3, 0.0)):
        against_exact(g, render(zoom, cx, cy), zoom, cx, cy)
    # One renderer, a fine grid then a coarser one: its texture kept at the larger size, the grid read at its own.
    render(ZOOM * 7.5, -0.4, 0.55, fresh=False)
    against_exact(g, render(ZOOM * 0.6, 0.3, 0.0, fresh=False), ZOOM * 0.6, 0.3, 0.0)
    # --- Ends: Repeat and Reflect past a short straight path --------------------------------------------------------
    doc, g = scene(x1="-0.4", y1="0.1", x2="0.3", y2="-0.2")
    for ends in ('REPEAT', 'REFLECT'):
        g.gradient_ends = ends
        against_exact(g, against_twin(g, ends))
    # --- Radial, squashed and reflected: worked out per pixel -------------------------------------------------------
    doc, g = scene(x1="-0.3", y1="0.2", x2="0.5", y2="0.5")
    g.gradient_type = 'RADIAL'
    g.gradient_squash = 0.4
    g.gradient_ends = 'REFLECT'
    against_exact(g, against_twin(g, "Radial"))
    against_exact(g, render(ZOOM * 4.0, 0.2, 0.3), ZOOM * 4.0, 0.2, 0.3)
    # --- See-through stops: premultiplied, as the CPU's ------------------------------------------------------------
    doc, g = scene(color1="#2040a080", color2="#ffe08000")
    against_twin(g, "see-through")
    # --- Bent by a cage, its path cut by the deform's Precision: still drawn, as the CPU's ------------------------
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    assert ops.layer.new() == {'FINISHED'}
    cage = oanim.data.layers.active
    cage.name = "Cage"
    assert cage.add_primitive("BOX", [(-0.25, -0.25), (0.25, 0.25)], fill=False)
    cage.visible = False
    assert ops.layer.new_gradient(x1="-1.3", y1="0", x2="1.3", y2="0", color1="#1a3d8f", color2="#ffd27a") == {'FINISHED'}
    name = oanim.data.layers.active.name
    assert ops.object.modifier_add(type="CAGE_DEFORM") == {'FINISHED'}
    g = oanim.data.layers[name]
    g.modifier_set(0, layer="Cage", shape=oanim.data.layers["Cage"].shapes[0][0], cage_method="ENVELOPE", precision=0.002)
    doc.frame_current = 1
    cage = oanim.data.layers["Cage"]
    for i, p in enumerate(cage.points):
        if p[0] > 0.0:
            cage.set_point(i, (p[0] + 0.05, p[1] - 0.1))
    g = oanim.data.layers[name]
    assert len(g.evaluated()[0]) > 2, "the deform cut the path"
    shot = against_twin(g, "cut by a cage")
    middle = shot[(W * (H // 2) + 2) * 4:(W * (H // 2) + W - 2) * 4]
    assert min(middle[3::4]) >= 254, "it shows across the frame"
    against_exact(g, shot)
    print("gradient paint ok")
