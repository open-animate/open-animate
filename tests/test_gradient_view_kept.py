"""A gradient layer in the viewport is drawn by its paint shader every time, so moving the camera or zooming makes no
picture (a picture made from scratch cost a test rig 0.1 to 1.5 seconds a camera step), and each render, kept
renderer or not, is what a fresh renderer draws for that view. A Linear gradient's grid is worked out again only when
the view needs a finer or another part of it, and a change to the gradient (a stop's colour) shows at once.

Background runs have no GL: there this only says it was skipped. Run it in a window (a private copy, over remote
control) for the real check:
    OpenAnimate --python tests/test_gradient_view_kept.py   (or run_python over remote control)
"""

import oanim
from oanim import _oanim

ops = oanim.ops
W, H = 480, 270
ZOOM = H / 2.0 * 0.7

ops.wm.read_homefile(confirmed="1")
assert ops.layer.new_gradient(x1="-1", y1="0.2", x2="1", y2="-0.3") == {'FINISHED'}
g = oanim.data.layers.active
# A bent path, so the Linear gradient reads its grid.
g.place_handle(0, 0, "OUT", (-1.0, 1.2))
g.place_handle(0, 1, "IN", (1.0, 1.0))
camera = oanim.data.camera


def shown(zoom=ZOOM, cx=0.0, cy=0.0):
    # Every layer touched, as when the frame changes: the kept renderer draws only what changed, and a camera moved
    # from a script is no change to the gradient layer.
    return _oanim.render_kept(W, H, zoom, cx, cy, touch=True)[0]


def fresh(zoom=ZOOM, cx=0.0, cy=0.0):
    return _oanim.render_kept(W, H, zoom, cx, cy, fresh=True)[0]


def apart(a, b):
    """The most any channel differs."""
    return max(abs(x - y) for x, y in zip(a, b))


if _oanim.render_kept(W, H, ZOOM, 0.0, 0.0) is None:
    assert _oanim.gradient_images_made() == 0
    print("gradient view kept: no OpenGL here, skipped")
else:
    views = [dict()]
    # --- The camera moved, a little and far ------------------------------------------------------------------------
    for i in range(1, 6):
        camera.location_x = 0.06 * i
        camera.location_y = -0.03 * i
        views.append(dict())
    camera.location_x = 2.5
    views.append(dict())
    # --- Zoomed a little, far in on a part, and out ----------------------------------------------------------------
    views += [dict(zoom=ZOOM * z) for z in (1.1, 1.25, 0.8)]
    views += [dict(zoom=ZOOM * 3.0, cx=2.9, cy=0.4), dict(zoom=ZOOM * 9.0, cx=1.8, cy=-0.5), dict(zoom=ZOOM * 0.3)]
    for view in views:
        picture = shown(**view)
        truth = fresh(**view)
        assert apart(picture, truth) <= 1, ("as a fresh renderer draws it", view, apart(picture, truth))
    # --- What it shows changed (a stop's colour): shown at once -----------------------------------------------------
    view = dict(zoom=ZOOM * 3.0, cx=2.9, cy=0.4)
    before = shown(**view)
    assert ops.gradient.stop_set(stop="0", color="#e01a33") == {'FINISHED'}
    picture = shown(**view)
    assert apart(picture, before) > 40, ("the new colour shown", apart(picture, before))
    assert apart(picture, fresh(**view)) <= 1, "the new colour shown as a fresh renderer draws it"
    # --- The path bent another way: the grid worked out again ------------------------------------------------------
    g.place_handle(0, 0, "OUT", (-1.0, -1.4))
    picture = shown(**view)
    assert apart(picture, fresh(**view)) <= 1, "the new bend shown as a fresh renderer draws it"
    assert _oanim.gradient_images_made() == 0, "no picture made"
    print("gradient view kept ok")
