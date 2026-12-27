"""The Fill Pen and Fill Eraser (data/fill_paint). The Fill Pen joins what it paints to every fill of its colour it
touches, wherever the stroke starts, several becoming one shape (their points kept where the outlines don't change);
with none there, or one of another colour over the place, a new shape on top. The Fill Eraser cuts every fill it
touches.

The live preview and Ctrl with a real press need the window: checked live on a private copy.

Run with:  OpenAnimate --background --python tests/test_fill_paint.py
"""

import math

import oanim

wm = oanim.wm
ops = oanim.ops
doc = oanim.data.document
pixel = 2.0 / doc.height


def samples(path, count=80, seconds=0.5, pressure=1.0):
    rows = []
    for i in range(count):
        u = i / (count - 1)
        x, y = path(u)
        rows.append("%f,%f,%f,%f" % (x, y, pressure, u * seconds))
    return ";".join(rows)


def stroke(path, **kwargs):
    extra = {k: kwargs.pop(k) for k in list(kwargs) if k == "erase"}
    return ops.draw.stroke(samples=samples(path, **kwargs), pixel=pixel, **extra)


def line(ax, ay, bx, by):
    return lambda u: (ax + (bx - ax) * u, ay + (by - ay) * u)


def covers(layer, shape, x, y):
    return layer.shape_contains(shape, (x, y))


def fresh():
    ops.layer.new()
    return oanim.data.layers.active


# --- The kinds of pen, and each remembering its own -------------------------------------------------------------------
presets = {p["name"]: p for p in wm.draw_presets()}
assert presets["Fill Pen"]["mode"] == "FILL_PEN" and presets["Fill Pen"]["category"] == "Pens"
assert presets["Fill Eraser"]["mode"] == "FILL_ERASER" and presets["Fill Eraser"]["category"] == "Erasers"

ops.wm.tool_draw(mode="FILL_PEN")
assert wm.draw_settings()["mode"] == "FILL_PEN" and wm.draw_settings()["preset"] == "Fill Pen"
ops.wm.tool_draw(mode="FREEHAND")
assert wm.draw_settings()["preset"] == "Ink"
ops.draw.preset_load(name="Pencil")
ops.wm.tool_draw(mode="FILL_ERASER")
assert wm.draw_settings()["preset"] == "Fill Eraser"
ops.wm.tool_draw(mode="FREEHAND")
assert wm.draw_settings()["preset"] == "Pencil", "it comes back to the one it last used"
assert wm.draw_shelf()[0]["pen"] == "Pencil", "the Stroke Pen's tile is the brush it draws with"
ops.wm.tool_draw(mode="FILL_PEN")
assert wm.draw_settings()["preset"] == "Fill Pen"
ops.draw.preset_load(name="Fill Pen")
# The lines here end where the pen does: no lag.
wm.set_draw(stabilization=0.0)

# --- The Fill Pen paints a filled area, with no outline ---------------------------------------------------------------
layer = fresh()
wm.set_draw(fill_size=0.1)
assert stroke(line(-0.5, 0.0, 0.5, 0.0), pressure=1.0) == {"FINISHED"}
assert layer.shape_count == 1 and layer.curve_count == 1
look = layer.shape_style(0)
assert look["has_fill"] and not look["has_outline"], look
assert covers(layer, 0, 0.0, 0.0) and covers(layer, 0, 0.0, 0.045)
assert not covers(layer, 0, 0.0, 0.07), "as wide as the brush"
assert covers(layer, 0, 0.53, 0.0), "round at its end"
assert 3 <= layer.point_count <= 16, ("few points", layer.point_count)
ops.ed.undo()
assert layer.shape_count == 0, "one undo step"
ops.ed.redo()
assert layer.shape_count == 1

# A loop stays one area, a hole in it staying a hole.
layer = fresh()
wm.set_draw(fill_size=0.06)
circle = lambda u: (0.3 * math.cos(u * 2.0 * math.pi), 0.3 * math.sin(u * 2.0 * math.pi))
stroke(circle, count=200, seconds=1.0)
assert layer.shape_count == 1 and layer.curve_count == 2, (layer.shape_count, layer.curve_count)
assert covers(layer, 0, 0.3, 0.0) and covers(layer, 0, -0.3, 0.0)
assert not covers(layer, 0, 0.0, 0.0), "the hole"



def ids_of(layer):
    return set(layer.point_ids)


def through(x, top=0.4):
    """Down and up across y = 0 at `x`, starting there (so it starts on what is there)."""
    return lambda u: (x, top * math.sin(u * 2.0 * math.pi))


# --- The Fill Pen joins the fills of its colour ----------------------------------------------------------------------
layer = fresh()
ops.wm.tool_draw(mode="FILL_PEN")
wm.set_draw(fill_size=0.1)
stroke(line(-0.5, 0.0, 0.0, 0.0))
stroke(line(0.5, 0.5, 0.8, 0.5))
assert layer.shape_count == 2
first = [i for i in range(2) if covers(layer, i, -0.4, 0.0)][0]
kept = ids_of(layer)
assert stroke(line(-0.1, 0.0, 0.4, 0.0)) == {"FINISHED"}
assert layer.shape_count == 2, ("grown, not a new one", layer.shape_count)
assert covers(layer, first, -0.4, 0.0) and covers(layer, first, 0.35, 0.0), "one area"
left_end = [i for i, p in enumerate(layer.points) if p[0] < -0.45]
assert left_end and all(layer.point_ids[i] in kept for i in left_end), "its points where its outline didn't change"
assert not layer.shape_style(first)["has_outline"]
# On into another of the same colour: the two are one, with the points of both where nothing was painted.
first_id = layer.shape_ids[first]
right_end = {layer.point_ids[i]: p[:2] for i, p in enumerate(layer.points) if p[0] > 0.8}
left_now = {layer.point_ids[i]: p[:2] for i, p in enumerate(layer.points) if p[0] < -0.45}
stroke(line(0.35, 0.0, 0.6, 0.5))
assert layer.shape_count == 1 and layer.shape_ids[0] == first_id, "one shape, the one the stroke started on"
assert covers(layer, 0, -0.4, 0.0) and covers(layer, 0, 0.75, 0.5) and covers(layer, 0, 0.5, 0.3)
now = {layer.point_ids[i]: p[:2] for i, p in enumerate(layer.points)}
assert right_end and all(now.get(i) == p for i, p in {**right_end, **left_now}.items()), "both ends' points as they were"
ops.ed.undo()
assert layer.shape_count == 2 and covers(layer, first, 0.35, 0.0) and not covers(layer, first, 0.55, 0.45), "one undo step"

SKIN, BLUE = (0.95, 0.85, 0.7, 1.0), (0.2, 0.4, 0.8, 1.0)


def paint(color, path, size=0.1):
    wm.set_draw(fill_color=color, fill_size=size)
    return stroke(path)


def fills(layer):
    """Each shape's fill, lowest first: S(kin) or B(lue)."""
    return "".join("B" if layer.shape_style(i)["fill"][2] > 0.75 else "S" for i in range(layer.shape_count))


# Started on another colour it is a new shape on top, that one left as it is.
layer = fresh()
paint(SKIN, line(-0.5, 0.0, 0.5, 0.0))
below = layer.shape_runs(0)
paint(BLUE, line(0.0, 0.0, 0.0, 0.3))
assert fills(layer) == "SB" and layer.shape_runs(0) == below
assert covers(layer, 1, 0.0, 0.0) and covers(layer, 1, 0.0, 0.28)
# Starting on nothing, or on the other colour, it joins its own all the same.
paint(BLUE, line(0.0, 0.6, 0.0, 0.25))
assert fills(layer) == "SB" and covers(layer, 1, 0.0, 0.6) and covers(layer, 1, 0.0, 0.0)
paint(SKIN, line(0.3, 0.4, 0.3, 0.0))
assert fills(layer) == "SB" and covers(layer, 0, 0.3, 0.4) and covers(layer, 0, -0.4, 0.0)
# But not one under another colour where the paint goes: it would be hidden, so it is a new one on top.
paint(SKIN, line(-0.4, 0.0, 0.2, 0.0))
assert fills(layer) == "SBS" and covers(layer, 2, 0.0, 0.0), fills(layer)
# Nor is one hidden by what goes over it lifted, or lowered, past a colour lying on it.
layer = fresh()
paint(SKIN, line(-0.6, 0.0, -0.1, 0.0))
paint(BLUE, line(0.1, 0.0, 0.3, 0.0), 0.2)
paint(SKIN, line(0.2, 0.0, 0.2, 0.4))
assert fills(layer) == "SBS"
paint(SKIN, line(-0.5, 0.0, -0.5, 0.4))
paint(SKIN, line(-0.5, 0.4, 0.2, 0.4))
assert fills(layer) == "SBS", "the two aren't one: the blue lies between them"
assert covers(layer, 0, -0.2, 0.4) != covers(layer, 2, -0.2, 0.4) , "one of them took the paint"
assert covers(layer, 2, 0.2, 0.05), "and the upper one still covers the blue"
# Another opacity is another colour.
layer = fresh()
paint(SKIN, line(-0.5, 0.0, 0.0, 0.0))
paint(SKIN[:3] + (0.5,), line(-0.1, 0.0, 0.5, 0.0))
assert layer.shape_count == 2
wm.set_draw(fill_color=SKIN)

# Join Same Colour off: every stroke a shape of its own.
layer = fresh()
assert wm.draw_settings()["join_fills"]
wm.set_draw(join_fills=False)
paint(SKIN, line(-0.5, 0.0, 0.1, 0.0))
paint(SKIN, line(-0.1, 0.0, 0.5, 0.0))
assert layer.shape_count == 2
wm.set_draw(join_fills=True)
paint(SKIN, line(-0.4, 0.0, 0.4, 0.0))
assert layer.shape_count == 1, "on again: it joins both"

# A shape with a line takes the paint in, its line going round the new outline; of one with and one without, the one
# started on gives the look, or else the lowest.
layer = fresh()
wm.set_draw(fill_color=SKIN)
ops.mesh.primitive_box_add(x=0.0, y=0.0, width=0.8, height=0.8, fill="1")
corners = ids_of(layer)
assert stroke(line(0.38, 0.0, 0.7, 0.0)) == {"FINISHED"}
assert layer.shape_count == 1, layer.shape_count
look = layer.shape_style(0)
assert look["has_fill"] and look["has_outline"]
assert covers(layer, 0, 0.6, 0.0) and covers(layer, 0, -0.3, 0.0)
assert len(corners & ids_of(layer)) >= 3, "the corners the outline still runs through"
assert layer.shape_outline(0)[1], "still going all the way round"
for start_on_plain in (True, False):
    layer = fresh()
    ops.mesh.primitive_box_add(x=-0.5, y=0.0, width=0.4, height=0.4, fill="1")
    box_id = layer.shape_ids[0]
    stroke(line(0.4, 0.0, 0.6, 0.0))
    plain_id = layer.shape_ids[1]
    stroke(line(0.5 if start_on_plain else 0.8, 0.0, -0.5, 0.0))
    assert layer.shape_count == 1, (start_on_plain, layer.shape_count)
    assert layer.shape_ids[0] == (plain_id if start_on_plain else box_id)
    assert layer.shape_style(0)["has_outline"] == (not start_on_plain)

# A line round with no fill isn't a fill: the paint is a shape of its own, and a line over a fill doesn't keep paint
# from joining it.
layer = fresh()
layer.add_curve([(-0.3, -0.3), (0.3, -0.3), (0.3, 0.3), (-0.3, 0.3)], closed=True)
layer.set_shape_style(0, has_fill=False)
ops.mesh.select_none()
assert stroke(line(0.0, 0.0, 0.2, 0.0)) == {"FINISHED"}
assert layer.shape_count == 2 and not layer.shape_style(0)["has_fill"]
layer = fresh()
stroke(line(-0.5, 0.0, 0.0, 0.0))
layer.add_curve([(0.1, -0.3), (0.1, 0.3)], closed=False)
layer.set_shape_style(1, has_fill=False)
ops.mesh.select_none()
stroke(line(0.0, 0.0, 0.4, 0.0))
assert layer.shape_count == 2 and covers(layer, 0, 0.35, 0.0), "joined under the line"

# A sub shape has no colour of its own: the paint goes into the shape it is under, but not where a hole a sub shape
# cuts would take it away.
layer = fresh()
assert layer.add_primitive("BOX", [(-0.5, -0.5), (0.5, 0.5)], fill=True)
assert layer.add_primitive("CIRCLE", [(-0.2, -0.2), (0.2, 0.2)], fill=True)
for i in range(2):
    layer.set_shape_style(i, fill=SKIN)
box = [i for i in range(2) if covers(layer, i, 0.4, 0.4)][0]
circle = 1 - box
ops.mesh.select_none()
assert ops.mesh.shape_parent_set(shape=str(layer.shape_ids[circle]), parent=str(layer.shape_ids[box])) == {"FINISHED"}
circle = [i for i in range(2) if layer.shape_style(i)["parent"] >= 0][0]
assert ops.mesh.shape_op_set(shape=str(layer.shape_ids[circle]), op="SUBTRACT") == {"FINISHED"}
circle = [i for i in range(2) if layer.shape_style(i)["parent"] >= 0][0]
assert stroke(line(0.45, 0.0, 0.8, 0.0)) == {"FINISHED"}
assert layer.shape_count == 2, "into the box"
circle = [i for i in range(2) if layer.shape_style(i)["parent"] >= 0][0]
assert covers(layer, 1 - circle, 0.75, 0.0) and covers(layer, circle, 0.19, 0.0) and not covers(layer, circle, 0.21, 0.0)
assert stroke(line(0.0, 0.0, 0.05, 0.0)) == {"FINISHED"}
assert layer.shape_count == 3, "in the hole: a shape of its own, or it wouldn't show"
ops.ed.undo()
assert layer.shape_count == 2 and stroke(line(0.1, 0.0, 0.35, 0.0)) == {"FINISHED"}
assert layer.shape_count == 3, "over the hole's edge: the part in it would be lost"

# Mirror X: a stroke over the axis is one shape, both sides of it.
for join in (True, False):
    layer = fresh()
    wm.set_draw(join_fills=join)
    ops.layer.mirror_x_set(on="1")
    stroke(line(-0.4, 0.0, 0.05, 0.1))
    assert layer.shape_count == 1 and covers(layer, 0, 0.35, 0.01) and covers(layer, 0, -0.35, 0.01), join
    ops.layer.mirror_x_set(on="0")
wm.set_draw(join_fills=True)

# --- The Fill Eraser cuts every fill it touches -----------------------------------------------------------------------
layer = fresh()
ops.wm.tool_draw(mode="FILL_PEN")
wm.set_draw(fill_size=0.2)
stroke(line(-0.5, 0.0, 0.5, 0.0))
ops.wm.tool_draw(mode="FILL_ERASER")
wm.set_draw(fill_size=0.1)
assert stroke(through(0.0)) == {"FINISHED"}
assert layer.shape_count == 1, ("one shape, in two loops", layer.shape_count)
assert not covers(layer, 0, 0.0, 0.0), "the cut"
assert covers(layer, 0, -0.3, 0.0) and covers(layer, 0, 0.3, 0.0)
ops.ed.undo()
assert layer.shape_count == 1 and covers(layer, 0, 0.0, 0.0)
ops.ed.redo()
# Started on nothing, it cuts nothing: no step at all.
assert stroke(line(0.0, 0.6, 0.0, -0.6)) == {"CANCELLED"}

# Cutting a hole, and cutting it all away.
layer = fresh()
ops.wm.tool_draw(mode="FILL_PEN")
wm.set_draw(fill_size=0.3)
stroke(line(-0.5, 0.0, 0.5, 0.0))
ops.wm.tool_draw(mode="FILL_ERASER")
wm.set_draw(fill_size=0.05)
stroke(line(0.0, 0.0, 0.05, 0.0))
assert layer.shape_count == 1 and layer.curve_count == 2
assert not covers(layer, 0, 0.02, 0.0) and covers(layer, 0, 0.3, 0.0)
wm.set_draw(fill_size=0.9)
stroke(line(0.3, 0.0, -0.7, 0.0))
assert layer.shape_count == 0 and layer.point_count == 0, (layer.shape_count, layer.point_count)

# The shape's line follows the cut: one shape, the corners it doesn't reach kept.
layer = fresh()
ops.mesh.primitive_box_add(x=0.0, y=0.0, width=0.8, height=0.8, fill="1")
corners = ids_of(layer)
right = [layer.point_ids[i] for i, p in enumerate(layer.points) if p[0] > 0.3]
ops.wm.tool_draw(mode="FILL_ERASER")
wm.set_draw(fill_size=0.2)
assert stroke(line(0.0, 0.0, -0.6, 0.0)) == {"FINISHED"}
assert layer.shape_count == 1, layer.shape_count
assert layer.shape_style(0)["has_outline"] and layer.shape_style(0)["has_fill"]
assert not covers(layer, 0, -0.2, 0.0) and covers(layer, 0, 0.2, 0.0)
assert right and all(i in ids_of(layer) for i in right), "the right corners stay"

# Ctrl with the Fill Pen cuts.
layer = fresh()
ops.wm.tool_draw(mode="FILL_PEN")
wm.set_draw(fill_size=0.2)
stroke(line(-0.5, 0.0, 0.5, 0.0))
assert stroke(through(0.0), erase="1") == {"FINISHED"}
assert layer.shape_count == 1 and not covers(layer, 0, 0.0, 0.0)

# Selected Only: the shape it starts on, if selected.
layer = fresh()
stroke(line(-0.5, 0.0, -0.2, 0.0))
stroke(line(0.2, 0.0, 0.5, 0.0))
assert layer.shape_count == 2
ops.wm.tool_draw(mode="FILL_ERASER")
wm.set_draw(erase_selected=True, fill_size=0.3)
assert stroke(line(-0.35, 0.0, 0.7, 0.0)) == {"CANCELLED"}, "nothing selected"
left = [i for i in range(2) if covers(layer, i, -0.4, 0.0)][0]
right_points = {layer.point_ids[i]: p for i, p in enumerate(layer.points) if p[0] > 0.0}
layer.select_points([p for p in range(layer.point_count) if layer.points[p][0] < 0.0], True)
assert stroke(line(-0.35, 0.0, 0.7, 0.0)) == {"FINISHED"}
assert layer.shape_count == 2 and not covers(layer, left, -0.3, 0.0), "the left one cut"
now = {layer.point_ids[i]: p[:2] for i, p in enumerate(layer.points)}
assert covers(layer, 1 - left, 0.3, 0.0) and all(now.get(i) == p[:2] for i, p in right_points.items()),     "the right one as it was"
wm.set_draw(erase_selected=False)

# Every drawing picked in the Layers editor is cut: the same place on each, through their own transforms.
below = fresh()
ops.wm.tool_draw(mode="FILL_PEN")
wm.set_draw(fill_size=0.2)
stroke(line(-0.5, 0.0, 0.5, 0.0))
above = fresh()
stroke(line(-0.5, 0.0, 0.5, 0.0))
below.selected = True
above.selected = True
oanim.data.layers.active = above
ops.wm.tool_draw(mode="FILL_ERASER")
wm.set_draw(fill_size=0.1)
stroke(through(0.2))
assert not covers(below, 0, 0.2, 0.0) and not covers(above, 0, 0.2, 0.0), "both picked: both cut"
below.selected = False
stroke(through(0.0))
assert not covers(above, 0, 0.0, 0.0) and covers(below, 0, 0.0, 0.0), "no longer picked: not cut"

# A shape with keys is cut too: the points it keeps keep their keys.
layer = fresh()
ops.wm.tool_draw(mode="FILL_PEN")
wm.set_draw(fill_size=0.2)
stroke(line(-0.5, 0.0, 0.5, 0.0))
doc.frame_current = 10
ops.sculpt.stroke(brush="GRAB", path="-0.5,0.0;-0.5,0.1", radius=0.3, strength=1.0, falloff="CONSTANT")
moved = {layer.point_ids[i]: p for i, p in enumerate(layer.points) if p[0] < -0.4}
doc.frame_current = 0
ops.wm.tool_draw(mode="FILL_ERASER")
assert stroke(through(0.3)) == {"FINISHED"}
assert layer.shape_count == 1 and not covers(layer, 0, 0.3, 0.0)
doc.frame_current = 10
now = {layer.point_ids[i]: p for i, p in enumerate(layer.points)}
assert moved and all(i in now and abs(now[i][1] - moved[i][1]) < 1e-4 for i in moved), "kept with their keys"
doc.frame_current = 0
# And painting from it grows it.
ops.wm.tool_draw(mode="FILL_PEN")
stroke(line(0.0, 0.0, 0.0, 0.4))
assert layer.shape_count == 1, layer.shape_count

# --- Sub shapes that add to a fill are erased with it --------------------------------------------------------------------
# (The cut went in under them: they laid theirs back over it.)
def tree(op, wide=0.12, over=((0.02, 0.2), (0.3, -0.08), (0.58, 0.2), (0.3, 0.48))):
    layer = fresh()
    layer.add_curve(over, closed=True, fill=True)
    layer.add_curve([(0.27, 0.2), (0.41, -0.09), (0.64, 0.2)], closed=True, fill=True)
    for i in range(2):
        layer.set_shape_style(i, fill=SKIN, has_outline=False)
    ids = list(layer.shape_ids)
    ops.mesh.select_none()
    assert ops.mesh.shape_parent_set(shape=str(ids[1]), parent=str(ids[0])) == {"FINISHED"}
    ops.mesh.shape_op_set(shape=str(ids[1]), op=op)
    ops.wm.tool_draw(mode="FILL_ERASER")
    wm.set_draw(fill_size=wide, use_pressure=False)
    return layer


def painted(layer, y0, y1):
    shapes = [i for i in range(layer.shape_count) if layer.shape_style(i)["parent"] < 0]
    return sum(any(layer.evaluated_shape(i, (x / 100, y / 100))["contains"] and not layer.evaluated_shape(i)["tree_empty"]
                   for i in shapes) for x in range(-10, 75) for y in range(y0, y1))


for op in ("UNION", "EXCLUDE", "SUBTRACT", "INTERSECT"):
    layer = tree(op)
    before, above = painted(layer, 10, 20), painted(layer, 24, 45)
    assert stroke(line(-0.4, 0.15, 0.8, 0.15)) == {"FINISHED"}
    assert before > 100 and painted(layer, 10, 20) == 0, (op, "left under the eraser", painted(layer, 10, 20))
    assert painted(layer, 24, 45) == above, (op, "beside it", above, painted(layer, 24, 45))
    ops.ed.undo()
    assert painted(layer, 10, 20) == before
# The shape the others are under all erased: what a sub shape adds stays, in its colour; one that only cuts goes with it.
small = ((0.0, 0.2), (0.05, 0.15), (0.1, 0.2), (0.05, 0.25))
for op, left in (("UNION", 1), ("SUBTRACT", 0)):
    layer = tree(op, over=small)
    assert stroke(line(-0.1, 0.2, 0.12, 0.2)) == {"FINISHED"}
    assert layer.shape_count == left, (op, layer.shape_count)
    if left:
        assert covers(layer, 0, 0.45, 0.1) and layer.shape_style(0)["parent"] < 0, "what it added"
        assert all(abs(a - b) < 1e-4 for a, b in zip(layer.shape_style(0)["fill"], SKIN))

# A sub shape with a line of its own keeps it when it stays; the other keeps the line it had from the parent.
layer = fresh()
for x in (0.0, 0.5, 1.0):
    layer.add_curve([(x, 0.0), (x + 0.2, 0.0), (x + 0.2, 0.2), (x, 0.2)], closed=True, fill=True)
ids = list(layer.shape_ids)
ops.mesh.select_none()
layer.set_shape_style(0, fill=SKIN, has_outline=True, line=(0, 0, 1, 1), line_width=0.01)
for k in (1, 2):
    assert ops.mesh.shape_parent_set(shape=str(ids[k]), parent=str(ids[0])) == {"FINISHED"}
own = list(layer.shape_ids).index(ids[1])
layer.set_shape_style(own, use_parent_line=False, has_outline=True, line=(1, 0, 0, 1), line_width=0.04)


def line_of(shape):
    style = layer.shape_style(list(layer.shape_ids).index(shape))
    return style["use_parent_line"], style["has_outline"], tuple(style["line"][:3]), round(style["line_width"], 3)


ops.wm.tool_draw(mode="FILL_ERASER")
wm.set_draw(fill_size=0.5, use_pressure=False)
assert stroke(line(-0.1, 0.1, 0.15, 0.1)) == {"FINISHED"}
assert list(layer.shape_ids) == [ids[0], ids[2]] and layer.curve_count == 2, (layer.shape_ids, ids, layer.curve_count)
assert line_of(ids[0])[1:] == (True, (1.0, 0.0, 0.0), 0.04), ("the one that stays: its own", line_of(ids[0]))
assert line_of(ids[2]) == (False, True, (0.0, 0.0, 1.0), 0.01), ("the other: the parent's it had", line_of(ids[2]))
assert all(abs(a - b) < 1e-4 for a, b in zip(layer.shape_style(0)["fill"], SKIN)), layer.shape_style(0)

# One that cuts, drawn before the shape it cuts: with that one all erased nothing of it is left, no loose curve.
layer = fresh()
for x0, x1 in ((0.05, 0.1), (0.0, 0.2), (0.5, 0.9)):
    layer.add_curve([(x0, 0.0), (x1, 0.0), (x1, 0.2), (x0, 0.2)], closed=True, fill=True)
    layer.set_shape_style(layer.shape_count - 1, fill=SKIN, has_outline=False)
ids = list(layer.shape_ids)
ops.mesh.select_none()
for k, op in ((0, "SUBTRACT"), (2, "UNION")):
    assert ops.mesh.shape_parent_set(shape=str(ids[k]), parent=str(ids[1])) == {"FINISHED"}
    ops.mesh.shape_op_set(shape=str(ids[k]), op=op)
assert stroke(line(-0.1, 0.1, 0.15, 0.1)) == {"FINISHED"}
assert (layer.shape_count, layer.curve_count, layer.point_count) == (1, 1, 4), (
    layer.shape_count, layer.curve_count, layer.point_count)

# The same one level down, where the shape erased drew its parent's line: its other sub shapes keep that one.
layer = fresh()
for x0, x1 in ((-1.0, -0.5), (0.0, 0.2), (0.5, 0.7), (1.0, 1.2)):
    layer.add_curve([(x0, 0.0), (x1, 0.0), (x1, 0.2), (x0, 0.2)], closed=True, fill=True)
ids = list(layer.shape_ids)
ops.mesh.select_none()
for shape, parent in ((1, 0), (2, 1), (3, 1)):
    assert ops.mesh.shape_parent_set(shape=str(ids[shape]), parent=str(ids[parent])) == {"FINISHED"}
for shape, look in ((0, (0, 0, 1, 1)), (1, (0, 1, 0, 1)), (2, (1, 0, 0, 1))):
    layer.set_shape_style(list(layer.shape_ids).index(ids[shape]), fill=SKIN, has_outline=True, line=look, line_width=0.01)
layer.set_shape_style(list(layer.shape_ids).index(ids[2]), use_parent_line=False)
ops.mesh.select_none()
assert stroke(line(-0.1, 0.1, 0.15, 0.1)) == {"FINISHED"}
assert list(layer.shape_ids) == [ids[0], ids[1], ids[3]], (layer.shape_ids, ids)
assert line_of(ids[1])[:3] == (False, True, (1.0, 0.0, 0.0)), ("what stayed: its own", line_of(ids[1]))
assert line_of(ids[3])[1:3] == (True, (0.0, 0.0, 1.0)), ("the other: the line shown before", line_of(ids[3]))

print("fill paint: ok")
