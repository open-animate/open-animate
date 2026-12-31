"""Connect Lines (mesh.connect_lines, the right-click menu in the Shape modes): the loose ends of the selected strokes
joined nearest first, whatever order and way they were drawn in: ends that nearly touch become one point, a gap gets a
segment that carries on, an outline that goes all the way round closes and is filled. Overshoots are trimmed where the
strokes cross; an end on the side of another line is left alone; lines keep their widths; one undo step, and none when
there is nothing to join.

Run with:  OpenAnimate --background --python tests/test_connect_lines.py
"""

import json
import math
import os
import shutil
import tempfile
import zipfile

import _oanim
import oanim

ops, L, wm = oanim.ops, oanim.data.layers, oanim.wm
RED, BLUE = (1.0, 0.0, 0.0, 1.0), (0.0, 0.0, 1.0, 1.0)
DONE, NOT = {'FINISHED'}, {'CANCELLED'}


def scene(*lines, fill=False):
    ops.wm.read_homefile(confirmed="1")
    layer = L.active
    for line in lines:
        layer.add_curve(line)
        layer.set_shape_style(layer.shape_count - 1, has_fill=False)
    ops.mesh.select_all()
    return layer


def places(layer, points=None):
    return [tuple(layer.points[i][:2]) for i in (range(len(layer.points)) if points is None else points)]


def near(a, b, eps=1e-4):
    return math.dist(a, b) < eps


def said():
    return _oanim.banner_report()[3]


def closed(layer):
    """Whether the first shape is one line that goes all the way round."""
    runs = layer.shape_runs(0)
    assert len(runs) == 1 and len({c for c, _ in runs[0]}) == 1, runs
    return layer.curve_closed(runs[0][0][0])


def pick(layer, *shapes):
    ops.mesh.select_none()
    for shape in shapes:
        layer.select_points(sorted({p for run in layer.shape_runs(shape) for c, _ in run for p in layer.curve_points(c)}))


def arc(a0, a1, n=5, r=0.5, at=(0.0, 0.0)):
    return [(at[0] + r * math.cos(math.radians(a0 + (a1 - a0) * k / (n - 1))),
             at[1] + r * math.sin(math.radians(a0 + (a1 - a0) * k / (n - 1)))) for k in range(n)]


# --- Four strokes round a circle, drawn in any order and either way, gaps of 2 to 5 degrees ----------------------------
parts = [arc(2, 88), arc(180, 92), arc(183, 268), arc(357, 273)]
for order in ((0, 1, 2, 3), (2, 0, 3, 1), (3, 2, 1, 0)):
    layer = scene(*(parts[k] for k in order))
    before = places(layer)
    assert ops.mesh.connect_lines() == DONE
    assert layer.shape_count == 1 and layer.curve_count == 1 and closed(layer), (order, layer.shape_count)
    assert layer.shape_style(0)["has_fill"], "a closed outline is filled"
    assert "Connected 4 strokes" in said() and "open" not in said(), said()
    # The strokes stay where they are, and what joins them carries on round the circle.
    after = places(layer)
    assert len(after) == len(before) and all(min(math.dist(p, q) for q in after) < 1e-5 for p in before)
    for x, y in layer.evaluated_outline(0, steps=16)[0]:
        assert abs(math.hypot(x, y) - 0.5) < 0.008, (x, y)
    assert all(p[2] for p in layer.points), "the shape is selected"
    ops.ed.undo()
    assert layer.shape_count == 4 and places(layer) == before, "one undo step"

# --- One left open: said, its ends selected -----------------------------------------------------------------------------
layer = scene(*parts[:3])
assert ops.mesh.connect_lines() == DONE
assert layer.shape_count == 1 and not closed(layer) and not layer.shape_style(0)["has_fill"]
assert "Connected 3 strokes, 1 gap left open" in said(), said()
picked = [p[:2] for p in layer.points if p[2]]
assert len(picked) == 2 and all(min(math.dist(p, q) for q in (parts[0][0], parts[2][-1])) < 1e-5 for p in picked), picked
# Max Gap wider does the whole of it.
ops.ed.undo()
assert ops.mesh.connect_lines(max_gap=1.0) == DONE
assert closed(layer) and layer.shape_style(0)["has_fill"]
# Fill off: closed, and not filled.
ops.ed.undo()
assert ops.mesh.connect_lines(max_gap=1.0, fill=False) == DONE
assert closed(layer) and not layer.shape_style(0)["has_fill"]

# --- Ends that nearly touch become one point ----------------------------------------------------------------------------
layer = scene([(0.0, 0.0), (0.2, 0.1), (0.5, 0.0)], [(0.503, 0.002), (0.6, 0.3), (0.5, 0.6)])
assert ops.mesh.connect_lines() == DONE
assert len(layer.points) == 5 and any(near(p, (0.5015, 0.001)) for p in places(layer)), places(layer)

# --- The closest first, each end once ------------------------------------------------------------------------------------
layer = scene([(0.0, 0.0), (0.5, 0.0)], [(0.56, 0.0), (1.0, 0.0)], [(0.52, 0.0), (0.52, 0.5)])
assert ops.mesh.connect_lines() == DONE
# (The third's end is nearer the first's; the second is then too far from any end left.)
assert layer.shape_count == 2 and "Connected 2 strokes, 2 gaps left open" in said(), said()
joined = [{tuple(round(v, 2) for v in layer.points[i][:2]) for run in layer.shape_runs(s) for c, _ in run
           for i in layer.curve_points(c)} for s in range(2)]
assert any({(0.0, 0.0), (0.52, 0.5)} <= s for s in joined) and any((0.56, 0.0) in s and len(s) == 2 for s in joined), joined

# A line's own ends join last: a wide C and the stroke that fills its gap make one ring.
layer = scene(arc(20, 340, n=17), arc(-10, 9, n=3))
assert ops.mesh.connect_lines(max_gap=0.4) == DONE
assert layer.shape_count == 1 and closed(layer) and "Connected 2 strokes" in said(), said()

# (Nearer each other than to the stroke's, too.)
layer = scene(arc(6, 354, n=17), [(0.6, 0.07), (0.8, 0.0), (0.6, -0.07)])
assert ops.mesh.connect_lines(max_gap=0.2) == DONE
assert layer.shape_count == 1 and closed(layer) and "Connected 2 strokes" in said(), said()

# (Two C's facing each other, each nearly closed, a little further from one another than their own ends are.)
layer = scene([(-x, y) for x, y in ((0.055, 0.05), (0.3, 0.4), (0.6, 0.0), (0.3, -0.4), (0.055, -0.05))],
              [(0.055, 0.05), (0.3, 0.4), (0.6, 0.0), (0.3, -0.4), (0.055, -0.05)])
assert ops.mesh.connect_lines(max_gap=0.2) == DONE
assert layer.shape_count == 1 and closed(layer) and "Connected 2 strokes" in said(), said()

# An end that is a point of another line isn't loose: nothing joins it.
layer = scene([(0.0, 0.0), (0.5, 0.0), (1.0, 0.0)], [(0.5, 0.0), (0.5, 0.5)], [(0.52, -0.02), (0.6, -0.5)])
ops.mesh.select_none()
layer.select_points([1, 3])
assert ops.mesh.merge() == DONE and len(layer.points) == 6
ops.mesh.select_all()
assert ops.mesh.connect_lines() == NOT, said()

# --- One alone closes when its ends are close, and a short straight one doesn't ------------------------------------------
layer = scene(arc(5, 355, n=9))
assert ops.mesh.connect_lines() == DONE and closed(layer)
assert "Closed the line" in said(), said()
layer = scene([(0.0, 0.0), (0.05, 0.0)])
assert ops.mesh.connect_lines() == NOT
# A line of two points bent round closes too.
layer = scene([(0.0, 0.0), (0.04, 0.0)])
layer.place_handle(0, 0, "OUT", (-0.6, 0.6))
layer.place_handle(0, 1, "IN", (0.6, 0.6))
shown = layer.evaluated_outline(0, steps=64)[0]
assert ops.mesh.connect_lines() == DONE and closed(layer)
now = layer.evaluated_outline(0, steps=64)[0]
assert all(min(math.dist(p, q) for q in now) < 0.01 for p in shown), "the line stays where it was"

# --- Overshoot: two strokes crossing just past each other ----------------------------------------------------------------
cross = ([(0.0, 0.0), (0.3, 0.0), (0.55, 0.0)], [(0.5, -0.05), (0.5, 0.2), (0.5, 0.6)])
layer = scene(*cross)
assert ops.mesh.connect_lines() == DONE
assert layer.shape_count == 1 and len(layer.points) == 5, places(layer)
assert any(near(p, (0.5, 0.0), 1e-3) for p in places(layer)), places(layer)
assert max(x for x, _ in places(layer)) < 0.501 and min(y for _, y in places(layer)) > -0.001, "the tails are gone"
layer = scene(*cross)
assert ops.mesh.connect_lines(trim=False) == DONE
assert any(near(p, (0.55, 0.0)) for p in places(layer)), "not trimmed: joined end to end"

# --- An end on the side of another line, and points along a line, are left alone ------------------------------------------
layer = scene([(-0.5, 0.0), (0.0, 0.0), (0.5, 0.0)], [(0.0, 0.01), (0.0, 0.4)])
before = places(layer)
assert ops.mesh.connect_lines() == NOT and layer.shape_count == 2 and places(layer) == before
assert "Nothing to connect" in said() and "0.5" in said(), said()
layer = scene(arc(0, 90))
layer.add_curve([(0.0, 0.0), (0.2, 0.0), (0.2, 0.2)], closed=True, fill=True)
pick(layer, 1)
assert ops.mesh.connect_lines() == NOT and "no loose ends" in said(), said()

# --- The active shape's look, and each line its own width ----------------------------------------------------------------
layer = scene(parts[0], parts[1])
layer.set_shape_style(0, line=RED, line_width=0.01)
layer.set_shape_style(1, line=BLUE, line_width=0.04)
ops.mesh.select_none()
wm.select_click(*parts[1][2], 1000.0)
ops.mesh.select_all()
wm.select_click(*parts[0][2], 1000.0, shift=True)
wm.select_click(*parts[0][2], 1000.0, shift=True)
assert layer.active_shape == 0
assert ops.mesh.connect_lines() == DONE
style = layer.shape_style(0)
assert layer.shape_count == 1 and near(style["line"], RED), style
for (x, y), radius in zip(places(layer), layer.radii):
    want = 0.01 if x > 0.01 else 0.04
    assert abs(radius * style["line_width"] - want) < 1e-5, (x, y, radius, style["line_width"])

# --- A layer stretched: the gap as it shows -------------------------------------------------------------------------------
layer = scene([(-0.5, 0.0), (0.0, 0.0)], [(0.06, 0.0), (0.5, 0.0)])
layer.scale_x = 3.0
assert ops.mesh.connect_lines() == NOT, "0.18 apart as shown"
layer.scale_x = 1.0
assert ops.mesh.connect_lines() == DONE

# --- X mirror: each side its own shape ------------------------------------------------------------------------------------
right = ([(0.2, 0.0), (0.4, 0.1), (0.6, 0.0)], [(0.63, -0.02), (0.6, -0.4), (0.3, -0.5)])
layer = scene(*right, *([(-x, y) for x, y in line] for line in right))
assert ops.layer.mirror_x_set(on=True) == DONE
pick(layer, 0, 1)
assert ops.mesh.connect_lines() == DONE
assert layer.shape_count == 2, layer.shape_count
sides = [{x > 0 for x, _ in layer.evaluated_outline(s, steps=4)[0]} for s in range(2)]
assert sorted(map(sorted, sides)) == [[False], [True]], sides
assert all(x > 0 for (x, _), p in zip(places(layer), layer.points) if p[2]), "only the side picked stays picked"

def both_sides(*lines, on=(), picked=None, look=None, gap=0.2):
    """`lines` with their images (and `on`, each its own image) connected with X mirror on: how many shapes, after checking
    that the result is its own mirror image, looks and all."""
    layer = scene(*(side for line in lines for side in (line, [(-x, y) for x, y in line])), *on)
    for s in range(layer.shape_count):
        layer.set_shape_style(s, line=RED if s // 2 % 2 else BLUE)
    assert ops.layer.mirror_x_set(on=True) == DONE
    if picked is not None:
        pick(layer, *picked)
    if look is not None:
        _oanim.layer_set_active_shape(layer.id, look)
    ops.mesh.connect_lines(max_gap=gap)
    seen = [set(), set()]
    for s in range(layer.shape_count):
        for side, k in enumerate((1, -1)):
            line = sorted((round(k * x, 3) + 0.0, round(y, 3) + 0.0) for x, y in layer.evaluated_outline(s, steps=2)[0])
            seen[side].add((tuple(line), tuple(layer.shape_style(s)["line"])))
    assert all(any(len(a) == len(b) and c == d and max(map(math.dist, a, b)) < 0.003 for b, d in seen[1])
               for a, c in seen[0]), ("the two sides differ", layer.shape_count, places(layer))
    return layer.shape_count


# Both sides picked, their lines crossing the axis beside each other: joined into a loop, the line outside left on each side.
crossing, outside = [(-0.27, 0.13), (0.215, 0.17)], [(-0.61, 0.33), (-0.36, 0.23)]
assert both_sides(crossing) == 1
assert both_sides(outside, crossing) == 3
assert both_sides(crossing, outside) == 3
assert both_sides(outside, crossing, picked=[0, 2, 3]) == 3, "the last one's image is picked for it"
# Each side's own two: each in the look of the shape picked, or of its image.
for look in range(4):
    assert both_sides([(0.3, 0.0), (0.5, 0.1)], [(0.55, 0.1), (0.8, 0.0)], look=look) == 2
# A line along the axis can't go to one side alone; the two sides still join each other over it.
assert both_sides([(0.05, 0.0), (0.4, 0.1)], on=[[(0.0, 0.1), (0.0, 0.5)]]) == 2
assert both_sides([(0.15, 0.0), (0.4, 0.1)], on=[[(0.0, 0.1), (0.0, 0.5)]]) == 3
assert both_sides([(0.0, 0.0), (0.4, 0.1)], on=[[(0.0, 0.0), (0.0, 0.5)]]) == 2
# A line across the axis closed into a loop by one on each side: the points it gets to go round are on both sides.
assert both_sides([(0.35, 0.05), (0.1, 0.5)], on=[[(-0.3, 0.0), (0.0, 0.1), (0.3, 0.0)]]) == 1
# One line across the axis, a line at each end of it.
assert both_sides([(0.35, 0.0), (0.6, 0.1)], on=[[(-0.3, 0.0), (0.0, 0.1), (0.3, 0.0)]]) == 1
assert both_sides([(0.35, 0.0), (0.6, 0.1)], on=[[(-0.3, 0.0), (0.0, 0.1), (0.3, 0.0)]], picked=[0, 2]) == 1

# --- A line that crosses itself at a point of its own, its ends run on past it: both tails go and it closes there ---------
layer = scene([(-0.045, -0.16), (0.0, -0.1), (0.3, 0.2), (0.0, 0.4), (-0.3, 0.2), (0.0, -0.09), (0.045, -0.16)])
ops.mesh.select_none()
layer.select_points([1, 5])
assert ops.mesh.merge() == DONE and layer.curve_points(0) == [0, 1, 2, 3, 4, 1, 5], layer.curve_points(0)
pick(layer, 0)
assert ops.mesh.connect_lines() == DONE
assert layer.curve_count == 1 and layer.curve_closed(0) and len(layer.points) == 4, (layer.curve_points(0), layer.points)
assert min(y for _, y in places(layer)) > -0.11, places(layer)

# --- Lines that share a point already (some saved ones do), each joined to another: one shape, every line as wide as it was -
def meeting(lines, widths, shared):
    scene(*lines)
    folder = tempfile.mkdtemp(prefix="oanim_connect_")
    path = os.path.join(folder, "shared.oanim")
    assert ops.wm.save_as_mainfile(filepath=path) == DONE
    with zipfile.ZipFile(path) as z:
        parts = {n: z.read(n) for n in z.namelist()}
    project = json.loads(parts["document.json"])
    drawing = next(l["drawing"] for l in project["document"]["layers"] if "drawing" in l)
    middle = drawing["curves"][0]["points"][1]["point"]
    for c in range(1, shared):
        drawing["curves"][c]["points"][1]["point"] = middle
    parts["document.json"] = json.dumps(project).encode()
    with zipfile.ZipFile(path, "w") as z:
        for name, data in parts.items():
            z.writestr(name, data)
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == DONE
    shutil.rmtree(folder)
    layer = L.active
    for s, width in enumerate(widths):
        layer.set_shape_style(s, line_width=width)
    ops.mesh.select_all()
    was = {}
    for s, width in enumerate(widths):
        for c in {c for run in layer.shape_runs(s) for c, _ in run}:
            for i in layer.curve_points(c):
                was[tuple(round(v, 4) for v in layer.points[i][:2])] = layer.radii[i] * width
    assert layer.shape_count == len(lines) and len(set(layer.curve_points(0)) & set(layer.curve_points(1))) == 1
    assert ops.mesh.connect_lines() == DONE and layer.shape_count == 1, layer.shape_count
    now = layer.shape_style(0)["line_width"]
    for (x, y), radius in zip(places(layer), layer.radii):
        at = (round(x, 4), round(y, 4))
        if at in was and at != (0.0, 0.0):
            assert abs(radius * now - was[at]) < 1e-5, ("a line's width changed", at, radius * now, was[at])


meeting([[(-0.5, 0.0), (0.0, 0.0), (0.5, 0.0)], [(0.0, -0.5), (0.0, 0.0), (0.0, 0.5)], [(0.52, 0.0), (0.8, 0.0)],
         [(0.0, 0.52), (0.0, 0.8)]], [0.01, 0.04, 0.02, 0.03], 2)
# (One that runs through the point two lines are trimmed to.)
meeting([[(-0.5, 0.0), (0.0, 0.0), (0.04, 0.0)], [(0.0, -0.5), (0.0, 0.0), (0.0, 0.04)], [(-0.3, -0.3), (0.0, 0.0), (0.3, 0.3)]],
        [0.01, 0.02, 0.04], 3)

# --- Lines a pen lifted from, drawn at a light pressure: joined, they are as wide across the join as beside it
for how in ("connect", "segment", "pen", "extrude", "drawn on"):
    ops.wm.read_homefile(confirmed="1")
    ops.draw.preset_load(name="Ink")
    oanim.wm.set_draw(line_width=0.12, stabilize_window=0, weld=False)
    layer = L.active
    for x0 in (-0.7, -0.1 if how == "drawn on" else 0.1):
        oanim.wm.set_draw(weld=x0 == -0.1)
        rows = ["%r,0,0.4,%r" % (x0 + 0.6 * i / 30, 0.01 * i) for i in range(31)]
        assert ops.draw.stroke(samples=";".join(rows), pixel=1 / 540) == DONE
    end, start = layer.curve_points(0)[-1], layer.curve_points(1)[0]
    if how == "drawn on":
        assert len(layer.points) == len({tuple(p[:2]) for p in layer.points}), "welded"
    elif how == "connect":
        ops.mesh.select_all()
        assert ops.mesh.connect_lines(max_gap=".5", trim="0", fill="0") == DONE
    else:
        ops.mesh.select_none()
        layer.select_points([end, start] if how == "segment" else [end])
        if how == "segment":
            assert ops.mesh.make_segment() == DONE
        elif how == "extrude":
            _oanim.layer_extrude_selected(layer.id)
            assert ops.mesh.translate(move_x="0.12", move_y="0") == DONE
        else:
            ops.wm.tool_draw(mode="PEN")
            assert _oanim.pen_press(0.1, 0.0, 500.0, False, False)
            _oanim.pen_release(False)
    wide = {}
    for shape in range(layer.shape_count):
        for d in _oanim.traced_line_stamps(layer.id, shape, 1 / 540)["dabs"]:
            wide[round(d[0], 2)] = max(wide.get(round(d[0], 2), 0.0), d[6])
    beside = wide[-0.5]
    across = {x: w for x, w in wide.items() if -0.2 < x < 0.0}
    assert len(across) > 5 and min(across.values()) > 0.8 * beside, (how, "pinched", beside, across)

# --- A shape that goes round through two points, as erasers and an applied Intersect leave them, isn't picked: joining points of
# another line leaves it whole
for how in ("merge", "distance", "connect"):
    ops.wm.read_homefile(confirmed="1")
    layer = L.active
    for ring in ([(-.85, .25), (-.5, -.1), (-.85, -.45), (-1.2, -.1)], [(-.47, .63), (-.12, .28), (-.47, -.07), (-.82, .28)]):
        layer.add_curve(ring, closed=True, fill=True)
    both = [str(s[0]) for s in layer.shapes]
    assert ops.mesh.shape_parent_set(shape=both[1], parent=both[0]) == DONE
    assert ops.mesh.shape_op_set(shape=both[1], op="INTERSECT") == DONE and ops.mesh.shape_apply(shape=both[1]) == DONE
    leaf = [c for c in layer.shown()[1]]
    assert len(leaf) == 1 and len(leaf[0][0]) == 2 and leaf[0][1], leaf
    n = len(layer.points)
    layer.add_curve([(.3, -.3), (.7, -.3), (.75, .2), (.7, .25), (.3, .3)], closed=True, fill=True)
    layer.add_curve([(.1, -.45), (.4, -.5)])
    layer.add_curve([(.45, -.5), (.8, -.45)])
    ops.mesh.select_none()
    layer.select_points([n + 5, n + 6, n + 7, n + 8] if how == "connect" else [n + 2, n + 3])
    was = str(layer.shapes[0])
    assert {"merge": ops.mesh.merge, "distance": lambda: ops.mesh.merge_by_distance(distance=".2"),
            "connect": lambda: ops.mesh.connect_lines(max_gap=".1", trim="0", fill="0")}[how]() == DONE, how
    now = layer.shown()[1][0]
    assert len(now[0]) == 2 and now[1] and str(layer.shapes[0]) == was, (how, now, was, layer.shapes[0])

# --- With Mirror X, on a layer that shows sheared or turned in an unevenly sized group, a gap shows wider on one side than on
# the other: what joins on one side joins on the other, with one side's lines picked or both
for how in ("plain", "sheared", "turned in an uneven group"):
    for one_side in (False, True):
        joined = []
        for gap in [0.08 + 0.01 * i for i in range(19)]:
            ops.wm.read_homefile(confirmed="1")
            layer = L.active
            assert ops.layer.mirror_x_set(on="1") == DONE
            for s in (1, -1):
                layer.add_curve([(s * .5, .3), (s * .35, .2), (s * .2, .1)], closed=False)
                layer.add_curve([(s * .12, 0), (s * .2, -.15), (s * .3, -.3)], closed=False)
            if how == "sheared":
                layer.shear_x = 25
            elif how != "plain":
                name = layer.name
                assert ops.layer.group() == DONE
                L.active.scale_x, L.active.scale_y = 1.5, .8
                ops.layer.select_none()
                L.active = L[name]
                layer = L[name]
                layer.rotation = 30
            ops.mesh.select_none()
            layer.select_points([i for i, p in enumerate(layer.points) if p[0] > 0 or not one_side])
            ops.mesh.connect_lines(max_gap=repr(gap), trim="0", fill="0")
            layer = L.active
            sides = [sum(sum(layer.points[p][0] for p in layer.curve_points(c)) * s > 0 for c in range(layer.curve_count))
                     for s in (1, -1)]
            assert sides[0] == sides[1], (how, "one side picked" if one_side else "both picked", gap, sides)
            joined.append(sides[0] == 1)
        # Too wide at the first gaps, near enough at the last.
        assert joined == sorted(joined) and joined[-1] and not joined[0], (how, one_side, joined)

print("connect lines: ok")
