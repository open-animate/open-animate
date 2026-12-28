"""The Bezier Pen's Alt: a point placed with Alt held is sharp (curvature 0), the others smooth; Alt counts as the press
is let go, so it can be pressed or let go of while the new point is dragged; Alt-clicking the curve's last point
switches it between sharp and smooth, as one undo step and without adding a point; Alt-clicking the first point closes
the curve with that point sharp. Through the viewport's own press, drag and release (`_oanim.pen_press`, `pen_drag`,
`pen_release`).

Run with:  OpenAnimate --background --python tests/test_pen_sharp_points.py
"""

import _oanim
import oanim

ops = oanim.ops
ZOOM = 500.0  # screen pixels a layer unit: the pick reach is a few hundredths
SMOOTH = 0.3


def fresh():
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new() == {"FINISHED"}
    ops.wm.tool_draw(mode="PEN")
    return oanim.data.layers.active


def click(x, y, alt=False, release_alt=None, drag_to=None, drag_alt=None):
    """A press at (x, y), dragged to `drag_to` (Alt as `drag_alt`), let go (Alt as `release_alt`, else as pressed)."""
    assert _oanim.pen_press(x, y, ZOOM, alt, False)
    if drag_to is not None:
        _oanim.pen_drag(drag_to[0], drag_to[1], alt if drag_alt is None else drag_alt)
    _oanim.pen_release(alt if release_alt is None else release_alt)


def curv(layer, curve=0):
    return [round(c, 4) for c in layer.curve_curvatures(curve)]


# --- Alt held through the click: that point sharp, the others smooth -------------------------------------------------
layer = fresh()
click(-0.3, 0.0)
click(0.0, 0.2, alt=True)
click(0.3, 0.0)
assert layer.curve_count == 1 and layer.point_count == 3, (layer.curve_count, layer.point_count)
assert curv(layer) == [SMOOTH, 0.0, SMOOTH], curv(layer)

# A sharp point bends the line there: the segments meet at an angle, not in a smooth turn.
pts, _ = layer.shape_outline(0, 16)
mid = min(range(len(pts)), key=lambda i: (pts[i][0]) ** 2 + (pts[i][1] - 0.2) ** 2)
a, b, c = pts[mid - 1], pts[mid], pts[mid + 1]
d1 = (b[0] - a[0], b[1] - a[1])
d2 = (c[0] - b[0], c[1] - b[1])
cos = (d1[0] * d2[0] + d1[1] * d2[1]) / ((d1[0] ** 2 + d1[1] ** 2) ** 0.5 * (d2[0] ** 2 + d2[1] ** 2) ** 0.5)
assert cos < 0.9, "a corner at the sharp point: %.3f" % cos

# --- Alt counts as the press is let go ----------------------------------------------------------------------------------
layer = fresh()
click(-0.3, 0.0)
click(0.0, 0.2, alt=False, drag_to=(0.0, 0.25), drag_alt=True, release_alt=True)
assert curv(layer)[-1] == 0.0, "Alt pressed while dragging: sharp"
click(0.3, 0.0, alt=True, drag_to=(0.3, 0.05), drag_alt=False, release_alt=False)
assert curv(layer)[-1] == SMOOTH, "Alt let go before the release: smooth"
click(0.4, 0.3, alt=False, release_alt=True)
assert curv(layer)[-1] == 0.0, "Alt pressed just before letting go, not dragged: sharp"
# While it is dragged, the point shows as Alt is held now.
assert _oanim.pen_press(0.6, 0.0, ZOOM, False, False)
_oanim.pen_drag(0.6, 0.0, True)
assert curv(layer)[-1] == 0.0, "sharp while Alt is held during the drag"
_oanim.pen_drag(0.6, 0.0, False)
assert curv(layer)[-1] == SMOOTH, "smooth again once it is let go"
_oanim.pen_release(False)

# --- Alt-click on the last point switches it, one undo step, no new point ----------------------------------------------
layer = fresh()
click(-0.3, 0.0)
click(0.0, 0.2)
points = layer.point_count
click(0.0, 0.2, alt=True)
assert layer.point_count == points, "no point added: %d" % layer.point_count
assert curv(layer) == [SMOOTH, 0.0], curv(layer)
click(0.0, 0.2, alt=True)
assert curv(layer) == [SMOOTH, SMOOTH], "switched back: %s" % curv(layer)
ops.ed.undo()
assert curv(layer) == [SMOOTH, 0.0], "one undo step a switch: %s" % curv(layer)
ops.ed.undo()
assert curv(layer) == [SMOOTH, SMOOTH] and layer.point_count == points, curv(layer)

# --- Alt-click on the first point closes the curve with that point sharp ------------------------------------------------
layer = fresh()
click(-0.3, -0.2)
click(0.3, -0.2)
click(0.0, 0.3)
click(-0.3, -0.2, alt=True)
assert layer.point_count == 3, layer.point_count
_, closed = layer.shape_outline(0, 8)
assert closed, "closed"
assert curv(layer) == [0.0, SMOOTH, SMOOTH], curv(layer)

# Plainly clicked, the first point stays smooth.
layer = fresh()
click(-0.3, -0.2)
click(0.3, -0.2)
click(0.0, 0.3)
click(-0.3, -0.2)
_, closed = layer.shape_outline(0, 8)
assert closed and curv(layer) == [SMOOTH, SMOOTH, SMOOTH], curv(layer)

# --- With Mirror X: the mirror image's last point goes with it, in the same step, on the same layer and on its partner --------
for name in ("One", "Ear_L"):
    layer = fresh()
    layer.name = name
    if name == "Ear_L":
        ops.layer.new()
        oanim.data.layers.active.name = "Ear_R"
        oanim.data.layers.active = layer
    assert ops.layer.mirror_x_set(on="1") == {"FINISHED"}
    ops.wm.tool_draw(mode="PEN")
    for p in ((.2, -.3), (.6, 0), (.3, .4)):
        click(*p)
    other = layer if name == "One" else next(l for l in oanim.data.layers.all() if l.name == "Ear_R")
    mine = lambda: [curv(layer), curv(other, other.curve_count - 1)]
    assert mine() == [[SMOOTH] * 3] * 2, (name, mine())
    for last in (0.0, SMOOTH):
        click(.3, .4, alt=True)
        assert mine() == [[SMOOTH, SMOOTH, last]] * 2, (name, mine())
    ops.ed.undo()
    assert mine() == [[SMOOTH, SMOOTH, 0.0]] * 2, (name, mine())

print("test_pen_sharp_points: ok")
