"""Edges mode picks edges, not their points: picking two edges whose points are also the ends of another edge (two
loops joined by two lines) picks those two only. The edge between them isn't highlighted, deleted
or dragged; Ctrl takes one edge away and leaves the other; Select All picks every edge and Invert the others; going
to Points mode picks by points again; the pick is saved. Each section builds its own scene.

Run with:  OpenAnimate --background --python tests/test_edge_select.py
"""

import os
import tempfile

import oanim
import _oanim

# The plain colours, which the numbers here are of.
_oanim.theme_preset_set("Grey")

ops = oanim.ops
wm = oanim.wm
ZOOM = 200.0
BLACK = (0.0, 0.0, 0.0)
ORANGE = "#FF8C00"


def two_loops():
    """Two loops joined by two straight lines at 3-way points."""
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new() == {"FINISHED"}
    layer = oanim.data.layers.active
    layer.add_curve([(0.0, 0.0), (0.5, -0.3), (1.0, 0.0), (0.5, 0.3)], closed=True)
    layer.add_curve([(2.0, 0.0), (2.5, -0.3), (3.0, 0.0), (2.5, 0.3)], closed=True)
    layer.add_curve([(1.0, 0.0), (2.0, 0.0)])
    layer.add_curve([(0.5, 0.3), (2.5, 0.3)])
    ops.mesh.select_mode_point()
    ops.mesh.select_all()
    assert ops.mesh.merge_by_distance(distance=0.001) == {"FINISHED"}
    assert layer.point_count == 8, layer.point_count
    ops.mesh.select_none()
    assert ops.mesh.select_mode_edge() == {"FINISHED"}
    return layer


def index(layer, xy):
    return next(i for i, p in enumerate(layer.points) if abs(p[0] - xy[0]) < 1e-5 and abs(p[1] - xy[1]) < 1e-5)


def edge(layer, a, b):
    """The (curve, segment) from the point at `a` to the one at `b`, either way along."""
    pa, pb = index(layer, a), index(layer, b)
    for c in range(layer.curve_count):
        pts = layer.curve_points(c)
        n = len(pts)
        for s in range(n if layer.curve_closed(c) else n - 1):
            if {pts[s], pts[(s + 1) % n]} == {pa, pb}:
                return (c, s)
    raise AssertionError("no edge %s-%s" % (a, b))


def picked_points(layer):
    return sorted(i for i, p in enumerate(layer.points) if p[2])


def pick_both(layer):
    """Click the lower joining line, Shift click the upper one."""
    wm.select_click(1.5, 0.0, ZOOM)
    wm.select_click(1.5, 0.3, ZOOM, shift=True)
    return [edge(layer, (1.0, 0.0), (2.0, 0.0)), edge(layer, (0.5, 0.3), (2.5, 0.3))]


# --- Two edges picked: only those two, though their four points are also the ends of the loops' edges between them ----
layer = two_loops()
lines = pick_both(layer)
between = [edge(layer, (1.0, 0.0), (0.5, 0.3)), edge(layer, (2.0, 0.0), (2.5, 0.3))]
assert sorted(layer.selected_edges) == sorted(lines), ("the two lines only", layer.selected_edges, lines, between)
assert len(picked_points(layer)) == 4, picked_points(layer)

# Not highlighted: the loop edge between the picks draws plain, no fade, the lines orange.
wires = wm.overlay_colors(layer, BLACK, BLACK, 0.0)["wires"]
lower = [w for w in wires if 1.05 < min(w["a"][0], w["b"][0]) and max(w["a"][0], w["b"][0]) < 1.95
         and abs(w["a"][1]) < 1e-4]
assert lower and all(w["color"] == ORANGE for w in lower), ("the picked line orange", lower[:2])
loop_edge = [w for w in wires if max(w["a"][0], w["b"][0]) <= 1.0 + 1e-4 and min(w["a"][1], w["b"][1]) > 0.02
             and max(w["a"][1], w["b"][1]) < 0.295 and min(w["a"][0], w["b"][0]) >= 0.5 - 1e-4]
assert loop_edge and all(w["color"] != ORANGE and w["color_b"] is None for w in loop_edge), \
    ("the loop edge between the picks plain", loop_edge[:2])

# Delete Edges takes the two lines only: the loops stay closed.
assert ops.mesh.delete_edges() == {"FINISHED"}
assert layer.curve_count == 2 and layer.curve_closed(0) and layer.curve_closed(1), \
    [(layer.curve_points(c), layer.curve_closed(c)) for c in range(layer.curve_count)]

# --- Ctrl click takes one edge away and keeps the other with both its points -------------------------------------------
layer = two_loops()
lines = pick_both(layer)
wm.select_click(1.5, 0.0, ZOOM, ctrl=True)
assert layer.selected_edges == [lines[1]], (layer.selected_edges, lines)
assert picked_points(layer) == sorted([index(layer, (0.5, 0.3)), index(layer, (2.5, 0.3))]), picked_points(layer)

# --- Pressing on a picked edge to drag keeps the pick; pressing on the edge between picks that edge alone ---------------
layer = two_loops()
lines = pick_both(layer)
grabbed = wm.select_press_grab(1.5, 0.0, ZOOM, drag=True)
assert sorted(layer.selected_edges) == sorted(lines), ("a picked edge drags the whole pick", layer.selected_edges)
grabbed = wm.select_press_grab(0.8, 0.22, ZOOM, drag=True)
assert layer.selected_edges == [edge(layer, (1.0, 0.0), (0.5, 0.3))], ("the edge between: it alone", layer.selected_edges)

# --- Select All picks every edge, Invert the others -----------------------------------------------------------------------
layer = two_loops()
lines = pick_both(layer)
assert ops.mesh.select_invert() == {"FINISHED"}
every = sorted(edge for c in range(layer.curve_count)
               for edge in [(c, s) for s in range(len(layer.curve_points(c)) if layer.curve_closed(c)
                                                  else len(layer.curve_points(c)) - 1)])
assert sorted(layer.selected_edges) == sorted(set(every) - set(lines)), layer.selected_edges
assert ops.mesh.select_all() == {"FINISHED"}
assert sorted(layer.selected_edges) == every, layer.selected_edges

# --- Points mode picks by points again; a deselected point lets its edges go -----------------------------------------------
layer = two_loops()
lines = pick_both(layer)
assert ops.mesh.select_mode_point() == {"FINISHED"}
assert len(layer.selected_edges) == 4, ("by points: all four edges between picked points", layer.selected_edges)
ops.mesh.select_mode_edge()
lines = pick_both(layer)
layer.select_points([index(layer, (1.0, 0.0))], False)
layer.select_points([index(layer, (1.0, 0.0))])
assert sorted(layer.selected_edges) == sorted(lines + [edge(layer, (1.0, 0.0), (0.5, 0.3))]), \
    ("a point picked by a script picks its edges", layer.selected_edges)

# --- The pick is saved --------------------------------------------------------------------------------------------------
layer = two_loops()
lines = pick_both(layer)
path = os.path.join(tempfile.mkdtemp(), "edges.oanim")
assert ops.wm.save_mainfile(filepath=path) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {"FINISHED"}
assert sorted(oanim.data.layers.active.selected_edges) == sorted(lines), oanim.data.layers.active.selected_edges

print("test_edge_select: ok")
