"""The Bezier Pen goes on with the line it was drawing, wherever that is by now: after Send to Back, or another line deleted, the
next piece went onto what had taken its place in the list. In another project, opened with a line under way, it begins a new one.

Run with:  OpenAnimate --background --python tests/test_pen_finds_its_line.py
"""
import os
import tempfile

import oanim
from oanim import _oanim

ops, layers = oanim.ops, oanim.data.layers
DONE = {"FINISHED"}


def click(x, y):
    assert _oanim.pen_press(x, y, 150.0, False, False)
    _oanim.pen_release(False)


def fresh(box=True):
    assert ops.wm.read_homefile(confirmed="1") == DONE
    oanim.data.document.frame_current = 0
    if box:
        layers.active.add_primitive("BOX", [(-1.2, -0.7), (-0.8, -0.3)], fill=True)
        ops.mesh.select_none()
    ops.wm.tool_draw(mode="PEN")


def lines():
    """How many points each curve has, and which curves each shape is made of."""
    layer = layers.active
    return ([len(layer.curve_points(c)) for c in range(layer.curve_count)],
            [sorted({c for run in layer.shape_runs(s) for c, _ in run}) for s in range(layer.shape_count)])


def line():
    for p in ((0.0, 0.0), (0.3, 0.3), (0.6, 0.0)):
        click(*p)


# --- The line's shape sent behind the box: the next piece is still the line's
fresh()
line()
assert lines() == ([4, 3], [[0], [1]]), lines()
assert ops.mesh.shape_lower_to_back() == DONE
click(0.9, 0.3)
assert lines() == ([4, 4], [[1], [0]]), lines()

# --- The box deleted: the line is the first curve now
fresh()
line()
layer = layers.active
ops.mesh.select_none()
layer.select_points(layer.curve_points(0))
assert ops.mesh.delete() == DONE
assert lines()[0] == [3], lines()
click(0.9, 0.3)
assert lines() == ([4], [[0]]), lines()

# --- Undone by a point: it goes on from the one before
fresh()
line()
assert ops.ed.undo() == DONE
click(0.9, 0.3)
assert lines() == ([4, 3], [[0], [1]]), lines()

# --- Begun on another line's first point, then taken back or deleted: that line isn't the pen's
for how in ("undone", "deleted"):
    fresh(box=False)
    layers.active.add_curve([(-1.0, 0.4), (-0.6, 0.5), (-0.3, 0.4)])
    ops.mesh.select_none()
    ops.wm.tool_draw(mode="PEN")
    click(-1.0, 0.4)
    click(-1.1, -0.2)
    click(-0.8, -0.5)
    assert lines()[0] == [3, 3], lines()
    if how == "undone":
        for _ in range(3):
            assert ops.ed.undo() == DONE
    else:
        layers.active.select_points([3, 4])
        assert ops.mesh.delete() == DONE
    assert lines()[0] == [3], lines()
    click(0.6, -0.4)
    click(0.9, -0.2)
    assert lines() == ([3, 2], [[0], [1]]), (how, lines())

# --- The line's own first point deleted, or dissolved: it still goes on from its last
for how in (ops.mesh.delete, ops.mesh.dissolve_points):
    fresh(box=False)
    line()
    click(0.9, 0.3)
    ops.mesh.select_none()
    layers.active.select_points([0])
    assert how() == DONE
    click(0.9, -0.4)
    click(0.5, -0.4)
    assert lines() == ([5], [[0]]), lines()

# --- Another project opened, or a new one begun, with a line under way
folder = tempfile.mkdtemp(prefix="oanim_pen_line_")
path = os.path.join(folder, "other.oanim")
fresh(box=False)
layers.active.add_curve([(-1.0, 0.4 - 0.2 * i) for i in range(5)])
ops.mesh.select_none()
assert ops.wm.save_as_mainfile(filepath=path) == DONE
fresh(box=False)
line()
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == DONE
ops.wm.tool_draw(mode="PEN")
click(0.9, 0.3)
assert lines()[0] == [5, 1], lines()
os.remove(path)
os.rmdir(folder)
fresh(box=False)
line()
fresh()
click(0.9, 0.3)
click(0.9, -0.3)
assert lines() == ([4, 2], [[0], [1]]), lines()

# --- A line begun on another line's end, its second click undone: the next goes on with it, not with that other line
for second in ((0.8, 0.4), (-0.4, 0.4)):
    fresh(box=False)
    layers.active.add_curve([(-0.8, 0.4), (-0.6, 0.6), (-0.4, 0.4)])
    layers.active.add_curve([(0.4, 0.4), (0.6, 0.6), (0.8, 0.4)])
    ops.mesh.select_all()
    ops.mesh.select_none()
    ops.wm.tool_draw(mode="PEN")
    click(-0.8, 0.4)
    click(*second)
    assert ops.ed.undo() == DONE
    click(0.7, -0.6)
    layer = layers.active
    assert lines() == ([3, 3, 2], [[0], [1], [2]]), (second, lines())
    ends = [layer.points[p][:2] for p in layer.curve_points(2)]
    assert max(abs(a - b) for p, q in zip(ends, ((-0.8, 0.4), (0.7, -0.6))) for a, b in zip(p, q)) < 1e-4, ends
# --- Going on from a line's first point, undone: the next click goes on from there again, not from the line's other end -----------
def neighbours(x, y):
    layer = layers.active
    at = lambda p: tuple(round(v, 2) for v in layer.points[p][:2])
    for c in range(layer.curve_count):
        places = [at(p) for p in layer.curve_points(c)]
        if (x, y) in places:
            i = places.index((x, y))
            return [places[j] for j in (i - 1, i + 1) if 0 <= j < len(places)]
    return None


class Picked(oanim.types.Operator):
    idname, label = "test.picked", "Select"

    def execute(self, context):
        return DONE


oanim.utils.register_class(Picked)
for end in ((0.2, 0.3), (0.8, 0.3)):
    for clicks in (1, 2):
        fresh(False)
        layers.active.add_curve([(0.2, 0.3), (0.5, 0.4), (0.8, 0.3)])
        ops.mesh.select_all()
        ops.mesh.select_none()
        layers.active.select_points([i for i, p in enumerate(layers.active.points) if abs(p[0] - end[0]) < 1e-3])
        ops.test.picked()  # (A click that picks is a step of its own.)
        for p in ((0.5, -0.2), (0.6, -0.5))[:clicks]:
            click(*p)
        for _ in range(clicks):
            assert ops.ed.undo() == DONE
        click(0.5, -0.2)
        assert neighbours(0.5, -0.2) == [end], ("goes on from", end, clicks, neighbours(0.5, -0.2))

# --- A line begun on one end of another and taken to its other end, undone to its first click: it is that line that goes on ----------
fresh(False)
layers.active.add_curve([(0.2, 0.3), (0.5, 0.4), (0.8, 0.3)])
ops.mesh.select_all()
ops.mesh.select_none()
for p in ((0.2, 0.3), (0.8, 0.3), (0.9, -0.4)):
    click(*p)
assert ops.ed.undo() == DONE and ops.ed.undo() == DONE
click(0.4, -0.5)
assert sorted(lines()[0]) == [2, 3], ("a line of its own from there", lines())

print("pen finds its line: ok")
