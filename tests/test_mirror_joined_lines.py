"""With Mirror X on, what joins lines does so on both sides: a line drawn from another's end or up to it with Weld Ends, the
Bezier Pen going on from a line's end (which bends as on this side) and up to another line's, F between two lines' ends, and
Join Fills. So do a line closed by the pen, one laid over another, and lines made in one step. And points in exactly the same
place, two lines' ends or two boxes' corners, each have an image of their own.
"""
import math

import oanim
from oanim import _oanim

ops, layers, wm, doc = oanim.ops, oanim.data.layers, oanim.wm, oanim.data.document
DONE = {"FINISHED"}


def fresh(*lines, **curve):
    """A drawing with Mirror X on and each of `lines` on its right side, and so on its left one too."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current = 0
    assert ops.layer.mirror_x_set(on="1") == DONE
    for line in lines:
        layers.active.add_curve(line, closed=curve.get("closed", False), fill=curve.get("fill", False))
        ops.mesh.select_all()  # (A step of its own, which is when its image is made.)
        ops.mesh.select_none()
    return layers.active


def segments(layer):
    """Every segment: its ends and where its handles reach."""
    out = []
    for c in range(layer.curve_count):
        at = [layer.points[p][:2] for p in layer.curve_points(c)]
        reach = [(ends[0], ends[1]) for _, *ends in layer.curve_handles(c)]
        n = len(at)
        for i in range(n if layer.curve_closed(c) else n - 1):
            j = (i + 1) % n
            out.append((at[i], reach[i][1][:2], reach[j][0][:2], at[j]))
    return out


def mirrored(layer):
    """How far the segment least like any other's reflection is from one. (One along the axis is both sides': it bends one way.)"""
    all_, worst = segments(layer), 0.0
    for a in all_:
        if abs(a[0][0]) < 1e-4 and abs(a[3][0]) < 1e-4:
            continue
        flip = [(-x, y) for x, y in a]
        worst = max(worst, min(max(math.dist(p, q) for p, q in zip(way, b)) for b in all_ for way in (flip, flip[::-1])))
    return worst


def near(x, y):
    layer = layers.active
    return min(range(layer.point_count), key=lambda i: math.dist(layer.points[i][:2], (x, y)))


def click(x, y):
    assert _oanim.pen_press(x, y, 500.0, False, False)
    _oanim.pen_release(False)


def check(what, curves=None, shapes=None):
    layer = layers.active
    assert mirrored(layer) < 2e-3, (what, "the two sides differ by", mirrored(layer), segments(layer))
    each = [sum(1 for p in layer.points if side * p[0] > 1e-4) for side in (1, -1)]
    assert each[0] == each[1], (what, "points joined on one side only", each)
    assert curves is None or layer.curve_count == curves, (what, layer.curve_count)
    assert shapes is None or layer.shape_count == shapes, (what, layer.shape_count)


# --- Drawn with Weld Ends from the end of the line there, up to it, and from one of its ends to the other ----------------------
def drawn(points):
    rows = ["%r,%r,1.0,%r" % (x, y, 0.01 * i) for i, (x, y) in enumerate(points)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=1 / 270.0) == DONE


def straight(a, b, n=30):
    return [(a[0] + (b[0] - a[0]) * i / n, a[1] + (b[1] - a[1]) * i / n) for i in range(n + 1)]


top, low = (0.3, 0.3), (0.3, -0.3)
for a, b in (((1.0, 0.3), top), (top, (1.0, 0.3)), (top, low), ((0.4, 0.6), (1.0, 0.6))):
    fresh()
    ops.wm.tool_draw(mode="FREEHAND")
    ops.draw.preset_reset(name="Ink")
    ops.draw.preset_load(name="Ink")
    wm.set_draw(line_width=0.05, line_color=(0, 0, 0, 1), fill=False, stabilize_window=0, weld=True)
    drawn([(0.3 + 0.3 * math.sin(math.pi * i / 39), 0.3 - 0.6 * i / 39) for i in range(40)])
    before = layers.active.point_count
    wm.set_draw(line_color=(1, 0, 0, 1))
    drawn(straight(a, b))
    check(("welded", a, b), curves=4, shapes=4)
    # Joined on this side, joined on that one: no point more there.
    assert (layers.active.point_count - before) % 2 == 0, (a, b, before, layers.active.point_count)

# --- The Bezier Pen: on from a line's end, to another's, from one's end where nothing goes on, and a line of its own -------------
fresh([(0.2, 0.3), (0.5, 0.6), (0.8, 0.3)])
ops.wm.tool_draw(mode="PEN")
layers.active.select_points([near(0.2, 0.3)])
click(0.4, -0.2)
check("the pen went on")
click(0.7, -0.4)
check("the pen went on twice", curves=2, shapes=2)

UPPER, LOWER = [(0.2, 0.3), (0.5, 0.35), (0.8, 0.3)], [(0.2, -0.3), (0.5, -0.25), (0.8, -0.3)]
fresh(UPPER, LOWER)
ops.wm.tool_draw(mode="PEN")
layers.active.select_points([near(0.2, 0.3)])
click(0.2, -0.3)
assert len(segments(layers.active)) == 10
check("the pen went to another line's end", curves=4, shapes=4)

fresh(UPPER, LOWER)
ops.wm.tool_draw(mode="PEN")
for at in ((0.8, 0.3), (1.1, 0.0), (0.8, -0.3)):
    click(*at)
assert len(segments(layers.active)) == 12
check("a pen line from one line's end to another's", curves=6, shapes=6)

fresh(UPPER)
drawn_along = [len(layers.active.shape_widths(s)) for s in range(2)]
ops.wm.tool_draw(mode="PEN")
for at in ((0.5, -0.2), (0.7, -0.4), (0.9, -0.1)):
    click(*at)
check("a pen line of its own", curves=4, shapes=4)
assert [len(layers.active.shape_widths(s)) for s in range(2)] == drawn_along, "the lines there don't run on along it"
assert len(segments(layers.active)) == 8

# To a point on the axis, which both sides share.
fresh([(0.0, 0.5), (0.0, -0.5)], UPPER)
ops.wm.tool_draw(mode="PEN")
layers.active.select_points([near(0.2, 0.3)])
click(0.0, 0.5)
check("the pen went to the axis")

# --- F between two lines' ends, then again to close and fill what is left ---------------------------------------------------------
fresh(UPPER, LOWER)
layers.active.select_points([near(0.2, 0.3), near(0.2, -0.3)])
assert ops.mesh.make_segment() == DONE
check("F joins two lines", curves=2, shapes=2)
ops.mesh.select_none()
layers.active.select_points([near(0.8, 0.3), near(0.8, -0.3)])
assert ops.mesh.make_segment() == DONE
check("F closes them", curves=2, shapes=2)
assert layers.active.curve_closed(0) and layers.active.curve_closed(1)


# --- Join Fills: each side's two boxes become one shape, not all four ---------------------------------------------------------------
def box(a, x=0.6):
    return [(x - a, -a), (x + a, -a), (x + a, a), (x - a, a)]


for how in ("join_fills", "make_segment"):
    layer = fresh(box(0.4), box(0.15), closed=True, fill=True)
    layer.select_points([i for i, p in enumerate(layer.points) if p[0] > 0])
    assert getattr(ops.mesh, how)() == DONE
    check(how, curves=4, shapes=2)

# --- Points in the same place, not joined ------------------------------------------------------------------------------------------
TWO = ([(0.2, 0.4), (0.5, 0.0)], [(0.5, 0.0), (0.8, 0.4)])
BOXES = ([(0.2, 0.2), (0.4, 0.2), (0.4, 0.4), (0.2, 0.4)], [(0.4, 0.2), (0.6, 0.2), (0.6, 0.4), (0.4, 0.4)])
EDITS = {
    "moved": lambda: ops.mesh.translate(move_x="0.1", move_y="-0.2"),
    "turned": lambda: ops.mesh.rotate(angle="30"),
    "slid": lambda: ops.mesh.slide(factor="0.3"),
    "widened": lambda: ops.mesh.radius_scale(factor="2"),
    "deleted": lambda: ops.mesh.delete_points(),
}
for lines, closed in ((TWO, False), (BOXES, True)):
    for name, edit in EDITS.items():
        for only_one in (False, True):
            layer = fresh(*lines, closed=closed, fill=closed)
            count = layer.point_count
            picked = [i for i, p in enumerate(layer.points) if p[0] > 0]
            if only_one:
                # One of the two lines: the other, its points in the same places, stays on both sides.
                line = next(c for c in range(layer.curve_count) if set(layer.curve_points(c)) <= set(picked))
                picked = list(layer.curve_points(line))
            layer.select_points(picked)
            assert edit() == DONE, name
            layer = layers.active
            what = (name, "one line" if only_one else "both", "boxes" if closed else "lines")
            if layer.point_count:
                assert mirrored(layer) < 2e-3, (what, mirrored(layer), segments(layer))
            assert layer.point_count == count - (2 * len(picked) if name == "deleted" else 0), (what, layer.point_count)
            widths = sorted(round(q[2], 3) for s in range(layer.shape_count) for q in layer.shape_widths(s))
            if name == "widened":
                assert len(set(widths)) == (2 if only_one else 1), (what, set(widths))

# --- The line already there goes along the axis, both sides sharing it, and then the pen takes it off it: the other side branches -
def sides(layer):
    """How many points each side has: those joined on one side only leave one more on the other."""
    return [sum(1 for p in layer.points if side * p[0] > 1e-4) for side in (1, -1)]


fresh([(0.0, 0.5), (0.0, -0.3)])
ops.wm.tool_draw(mode="PEN")
layers.active.select_points([near(0.0, -0.3)])
for at in ((0.4, -0.6), (0.7, -0.2)):
    click(*at)
    check(("off the axis", at))
    assert sides(layers.active)[0] == sides(layers.active)[1] > 0, sides(layers.active)

# --- A line closed by the pen, from either of its ends, and one drawn closed with Weld Ends: closed with the same bends ----------
for start, end in ((0, -1), (-1, 0)):
    fresh(UPPER)
    ops.wm.tool_draw(mode="PEN")
    layers.active.select_points([near(*UPPER[start])])
    click(0.5, -0.3)
    click(*UPPER[end])
    check(("closed by the pen", start))
    assert sides(layers.active) == [4, 4], (start, sides(layers.active))
    assert [layers.active.curve_closed(c) for c in range(layers.active.curve_count)] == [True, True], start
    # In one click, straight from one end to the other: the pen turns the line round first where it is its first point.
    fresh(UPPER)
    ops.wm.tool_draw(mode="PEN")
    layers.active.select_points([near(*UPPER[start])])
    click(*UPPER[end])
    check(("closed by one click", start))
    assert [layers.active.curve_closed(c) for c in range(layers.active.curve_count)] == [True, True], ("one click", start)

# --- A pen line over a segment that is there, and one to a point of its own again --------------------------------------------------
for clicks in ((UPPER[0], UPPER[1]), (UPPER[1], UPPER[0], (0.3, -0.4)), ((0.4, -0.3), (0.7, -0.5), (0.4, -0.3)),
               ((0.4, -0.3), (0.7, -0.5), UPPER[1], (0.7, -0.5))):
    fresh(UPPER)
    ops.wm.tool_draw(mode="PEN")
    for at in clicks:
        click(*at)
        check(("the pen over a line", clicks, at))
        layer = layers.active
        right = sum(1 for a, _, _, b in segments(layer) if a[0] > 0 and b[0] > 0)
        assert len(segments(layer)) == 2 * right and sides(layer)[0] == sides(layer)[1], (clicks, at, segments(layer), sides(layer))

# --- Of points in one place, the image is that of the line it is on, whichever was made first ----------------------------------------
fresh(*TWO)
ops.layer.mirror_x_set(on="0")
layers.active.select_points([i for i, p in enumerate(layers.active.points) if p[0] < 0])
assert ops.mesh.delete_points() == DONE
for line in reversed(TWO):
    layers.active.add_curve([(-x, y) for x, y in line])
    ops.mesh.select_all()
    ops.mesh.select_none()
ops.layer.mirror_x_set(on="1")
layer = layers.active
line = next(c for c in range(layer.curve_count) if near(0.2, 0.4) in layer.curve_points(c))
layer.select_points([next(p for p in layer.curve_points(line) if abs(layer.points[p][0] - 0.5) < 1e-3)])
assert ops.mesh.translate(move_x="0.1", move_y="-0.2") == DONE
assert mirrored(layers.active) < 2e-3, ("the other line's end moved", segments(layers.active))

# --- Lines made in one step, a third joined to the second of two with points in one place: so on the other side too -----------------
layer = fresh()
for line in ([(0.2, 0.4), (0.5, 0.0)], [(0.8, 0.4), (0.5, 0.0), (0.8, -0.4)], [(0.2, -0.6), (0.4, -0.5)]):
    layer.add_curve(line)
through, end = layer.curve_points(1)[1], layer.curve_points(2)[1]
layer.select_points([through, end])
assert ops.mesh.make_segment() == DONE
layer = layers.active
check("joined in one step")
for side in (1, -1):
    lines = [set(layer.curve_points(c)) for c in range(layer.curve_count)]
    middle = [p for p in range(layer.point_count) if math.dist(layer.points[p][:2], (side * 0.5, 0.0)) < 1e-3]
    on = sorted(sorted(len(line) for line in lines if p in line) for p in middle)
    assert on == [[2], [2, 3]], ("the third line goes from the second one's point", side, on)

# A pair of layers, the same.
fresh(*BOXES, closed=True, fill=True)
ops.layer.mirror_x_set(on="0")
layers.active.select_points([i for i, p in enumerate(layers.active.points) if p[0] < 0])
assert ops.mesh.delete_points() == DONE
layers.active.name = "Art_L"
assert ops.layer.symmetrize() == DONE
left, right = (next(l for l in layers.all() if l.name == n) for n in ("Art_L", "Art_R"))
layers.active = left
assert ops.layer.mirror_x_set(on="1") == DONE
left.select_points(range(8))
assert ops.mesh.translate(move_x="0.1", move_y="-0.2") == DONE
a = sorted((round(-p[0], 3), round(p[1], 3)) for p in left.points)
b = sorted((round(p[0], 3), round(p[1], 3)) for p in right.points)
assert max(math.dist(p, q) for p, q in zip(a, b)) < 2e-3, (a, b)

print("mirror joined lines: ok")
