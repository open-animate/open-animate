"""A Traced line's stamps follow its wire as shown, however much more it bends than on the setup frame (2026-12-17).

The stamps are laid on the setup line, walked in chords (as many as keep each segment within a tenth of a pixel of its
curve), and carried onto the line shown, each at the same place on the same chord. A box's edges are straight on the
setup frame, one chord each; with a corner keyed away its edges bend by their handles, and the stamps carried on that
one chord ran straight from point to point while the wire curved. Each section moves the corner and checks the stamps shown lie on the wire, for each Method the stamps
follow an animated line by and Follow Points at half.

Run with:  OpenAnimate --background --python tests/test_line_bends_with_wire.py
"""

import math

import oanim
from oanim import _oanim

ops = oanim.ops


def box(**brush):
    """A box with a brushed line, its top right corner keyed down and left on frame 10 (its handles kept, so its two
    edges bend), and `brush` set on its line."""
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    assert ops.layer.new() == {"FINISHED"}
    layer = oanim.data.layers.active
    assert layer.add_primitive("BOX", [(-0.5, -0.5), (0.5, 0.5)], fill=False)
    layer.set_shape_style(0, line=(0.0, 0.0, 0.0, 1.0), line_width=0.04)
    layer.select_points(range(4))
    for k, v in brush.items():
        assert ops.brush.setting_set(setting=k, value=str(v)) == {"FINISHED"}, (k, v)
    corner = max(range(4), key=lambda i: layer.points[i][0] + layer.points[i][1])
    doc.auto_key = True
    doc.frame_current = 10
    ops.mesh.select_none()
    layer.select_points([corner])
    assert layer.move_points((-0.45, -0.6))
    doc.frame_current = 11
    doc.frame_current = 10
    doc.auto_key = False
    return doc, layer


def wire(layer):
    """The line's wire as shown: each segment's Bezier from the points and the handles shown, finely sampled."""
    points = [p[:2] for p in layer.points]
    handles = _oanim.layer_evaluated_handles(layer.id, 0, True)
    n = len(points)
    out = []
    for i in range(n):
        j = (i + 1) % n
        a, b, c, d = points[i], handles[i][2], handles[j][1], points[j]
        for k in range(600):
            t = k / 600.0
            out.append(tuple((1 - t) ** 3 * a[q] + 3 * (1 - t) ** 2 * t * b[q] + 3 * (1 - t) * t * t * c[q]
                             + t ** 3 * d[q] for q in range(2)))
    return out


def off_wire(doc, layer, frame):
    """The furthest a stamp shown on `frame` is from the wire, in the document's pixels."""
    doc.frame_current = frame + 1
    doc.frame_current = frame
    layer = next(l for l in oanim.data.layers.all() if l.id == layer.id)
    w = wire(layer)
    dabs = _oanim.traced_line_stamps(layer.id, 0)["dabs"]
    assert len(dabs) > 50, len(dabs)
    pixel = 2.0 / doc.height
    return max(min(math.dist(d[:2], p) for p in w) for d in dabs) / pixel


def check(name, **brush):
    doc, layer = box(**brush)
    for frame in (0, 5, 10):
        off = off_wire(doc, layer, frame)
        assert off < 1.0, "%s: on frame %d a stamp is %.2f px off the wire (the line doesn't bend with it)" % (
            name, frame, off)


# --- Carried: each stamp on the same chord of its segment, as far along --------------------------------------------
check("Carried", animMiddle=0)

# --- Fade In, the default: carried, then spread over the line's length as shown --------------------------------------
check("Fade In", animMiddle=1)

# --- Draw Into Gaps: carried, each gap drawn into again -----------------------------------------------------------
check("Draw Into Gaps", animMiddle=4)

# --- Follow Points at half: half stuck to the points, half spread evenly along the line shown ----------------------
check("Follow Points 0.5", animMiddle=0, animFollow=0.5)

# --- Follow Pen Direction: each stamp turns as the wire turns where it is shown -------------------------------------------
def stamps_turn_with_wire():
    """A circle drawn with stamps turned along it, one point pulled far out: each stamp turns as much as the line runs
    differently where it shows (from its neighbours' places)."""
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    ops.layer.new()
    layer = oanim.data.layers.active
    layer.add_primitive("CIRCLE", [(-0.3, -0.3), (0.3, 0.3)], fill=False)
    layer.set_shape_style(0, line=(0, 0, 0, 1), line_width=0.02)
    layer.select_points(range(len(layer.points)))
    for k, v in {"align": 1, "animMiddle": 0}.items():
        assert ops.brush.setting_set(setting=k, value=str(v)) == {"FINISHED"}, (k, v)
    laid = _oanim.traced_line_stamps(layer.id, 0)["dabs"]
    doc.auto_key = True
    doc.frame_current = 5
    p = layer.points[0]
    layer.set_point(0, (p[0] * 2.2, p[1] * 2.2))
    doc.frame_current = 6
    doc.frame_current = 5
    shown = _oanim.traced_line_stamps(layer.id, 0)["dabs"]
    assert len(laid) == len(shown) > 50, (len(laid), len(shown))

    def way(d, i):
        a, b = d[(i - 1) % len(d)], d[(i + 1) % len(d)]
        return math.atan2(b[1] - a[1], b[0] - a[0])

    off = sorted(abs(math.remainder((shown[i][8] - laid[i][8]) - (way(shown, i) - way(laid, i)), 2 * math.pi))
                 for i in range(len(laid)))
    # (By the pulled point the line bends too sharply for its neighbours to say the way it runs: the middle stamp.)
    middle = math.degrees(off[len(off) // 2])
    assert middle < 0.05, "stamps turn %.3f degrees off the wire (the middle one): turned by chords?" % middle


stamps_turn_with_wire()

# --- A straight edge whose handles slide along it keeps its stamps where they were laid -----------------------------------
def handles_slid(method):
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    assert ops.layer.new() == {"FINISHED"}
    layer = oanim.data.layers.active
    layer.add_primitive("BOX", [(-0.5, -0.5), (0.5, 0.5)], fill=False)
    layer.set_shape_style(0, line=(0.0, 0.0, 0.0, 1.0), line_width=0.04)
    layer.select_points(range(4))
    assert ops.brush.setting_set(setting="animMiddle", value=str(method)) == {"FINISHED"}
    laid = _oanim.traced_line_stamps(layer.id, 0)["dabs"]
    # The bottom edge's handles, a third along it, slid nearer its points: still the same straight line.
    doc.auto_key = True
    doc.frame_current = 10
    _oanim.layer_move_handle(layer.id, 0, 0, "OUT", (-0.45, -0.5))
    _oanim.layer_move_handle(layer.id, 0, 1, "IN", (0.45, -0.5))
    doc.frame_current = 11
    doc.auto_key = False
    doc.frame_current = 10
    return doc, laid, _oanim.traced_line_stamps(layer.id, 0)["dabs"]


doc, laid, shown = handles_slid(0)
assert len(laid) == len(shown), (len(laid), len(shown))
moved = max(math.dist(a[:2], b[:2]) for a, b in zip(laid, shown)) / (2.0 / doc.height)
assert moved < 0.05, "Carried: the edge is the same straight line, yet a stamp moved %.2f px along it" % moved
doc, laid, shown = handles_slid(1)
assert len(shown) == len(laid), "Fade In: %d stamps shown, %d laid, on the same line" % (len(shown), len(laid))

# --- Stamps turn smoothly as an edge bends, not jumping where it is walked in a chord more --------------------------------
def turns_smooth(name, open_line, **brush):
    """An edge bent steadily by its handles over 100 frames (its points kept): the most any stamp turns from one frame to
    the next stays near the usual change, without a jump where the edge is walked in a chord more."""
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    assert ops.layer.new() == {"FINISHED"}
    layer = oanim.data.layers.active
    if open_line:
        layer.add_curve([(-0.5, -0.5), (0.5, -0.5)])
    else:
        layer.add_primitive("BOX", [(-0.5, -0.5), (0.5, 0.5)], fill=False)
    layer.set_shape_style(0, line=(0.0, 0.0, 0.0, 1.0), line_width=0.04)
    layer.select_points(range(len(layer.points)))
    for k, v in dict(brush, align=1, roundness=0.3).items():
        assert ops.brush.setting_set(setting=k, value=str(v)) == {"FINISHED"}, k
    hs = _oanim.layer_curve_handles(layer.id, 0)
    doc.auto_key = True
    doc.frame_current = 100
    o, i = hs[0][2], hs[1][1]
    _oanim.layer_move_handle(layer.id, 0, 0, "OUT", (o[0], o[1] - 1.5))
    _oanim.layer_move_handle(layer.id, 0, 1, "IN", (i[0], i[1] - 1.5))
    doc.frame_current = 101
    doc.auto_key = False

    def turns(frame):
        doc.frame_current = frame
        return [d[8] for d in _oanim.traced_line_stamps(layer.id, 0)["dabs"]]

    was = turns(60)
    changes = []
    for frame in range(61, 77):
        now = turns(frame)
        assert len(now) == len(was), (name, frame, len(now), len(was))
        changes.append((max(abs(math.remainder(a - b, 2 * math.pi)) for a, b in zip(was, now)), frame))
        was = now
    middle = sorted(c for c, _ in changes)[len(changes) // 2]
    worst, at = max(changes)
    assert worst <= 1.5 * middle, "%s: stamps' turns jump %.2f degrees on frame %d (%.2f a frame in the middle)" % (
        name, math.degrees(worst), at, math.degrees(middle))


turns_smooth("Carried", False, animMiddle=0)
# (Spread, on an open line: round a box's corners its stamps would slide from one edge to the next.)
turns_smooth("Follow Points 0.5", True, animMiddle=0, animFollow=0.5)

print("test_line_bends_with_wire: ok")
