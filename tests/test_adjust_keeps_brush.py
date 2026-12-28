"""Adjust Last Operation on a line the Draw tool made (Hold to Shape's, one drawn with Trim at Line Art, a shape added, a bucket's fill) makes it again
with the brush, colours and settings it was drawn with, not with those picked since; what the panel itself sets still
changes it, and the tool stays as it was left.

Run with:  OpenAnimate --background --python tests/test_adjust_keeps_brush.py
"""

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
FIN = {'FINISHED'}
RED, BLUE = (0.8, 0.1, 0.1, 1.0), (0.1, 0.2, 0.9, 1.0)

layer = layers.active
ops.wm.tool_draw(mode="FREEHAND")
wm.set_draw(line_width=0.02, line_color=RED, fill_color=RED)


def look():
    style = layers.active.shape_style(0)
    return tuple(round(v, 3) for v in style["line"]), round(style["line_width"], 4), style["brush"]


assert ops.draw.quick_shape(shape="ELLIPSE", center="0,0", radii="0.4,0.2", angle="0", circle="0") == FIN
drawn = look()
assert drawn[0] == RED and drawn[1] == 0.02, drawn
assert wm.last_operation() is not None

wm.set_draw(line_width=0.09, line_color=BLUE, fill_color=BLUE)
ops.wm.tool_select()
steps = wm.undo_history()[1]
assert wm.redo_last(circle="1") == "FINISHED"
assert look() == drawn, ("made again with what is picked now", look(), drawn)
xs, ys = [p[0] for p in layers.active.points], [p[1] for p in layers.active.points]
assert abs((max(xs) - min(xs)) - (max(ys) - min(ys))) < 1e-4, "what the panel set changes it"
assert wm.undo_history()[1] == steps, "one step still"
assert wm.tool() == "SELECT", "the tool is as it was left"

# Again after that, and with a value the panel gives in place of the brush's own.
assert wm.redo_last(circle="0") == "FINISHED" and look() == drawn, look()
assert wm.redo_last(line_width="0.05") == "FINISHED"
assert look()[0] == RED and look()[1] == 0.05, look()

# The next line is drawn with what is picked.
ops.wm.tool_draw(mode="FREEHAND")
assert ops.draw.quick_shape(shape="LINE", a="-0.5,0.6", b="0.5,0.6") == FIN
style = layers.active.shape_style(1)
assert tuple(round(v, 3) for v in style["line"]) == BLUE and abs(style["line_width"] - 0.09) < 1e-6, style

# A shape or a line added, and what the Fill Bucket fills.
for idname in ("mesh.primitive_box_add", "mesh.primitive_circle_add", "mesh.primitive_grid_add", "mesh.primitive_line_add", "draw.fill_bucket"):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    ops.wm.tool_draw(mode="FREEHAND")
    options, adjusted = {"fill": "1"}, {"fill": "1", "x": "0.1"}
    if idname == "draw.fill_bucket":
        assert ops.mesh.primitive_circle_add() == FIN
        options, adjusted = {"x": "960", "y": "540"}, {"x": "960", "y": "540", "close_gaps": "3"}
    elif idname in ("mesh.primitive_grid_add", "mesh.primitive_line_add"):
        options, adjusted = {}, {"x": "0.1"}
    wm.set_draw(line_width=0.02, line_color=RED, fill_color=RED)
    group, name = idname.split(".")
    assert getattr(getattr(ops, group), name)(**options) == FIN, (idname, wm.banner_report())
    layer = layers.active
    made = 0 if idname != "draw.fill_bucket" else next(i for i in range(2) if layer.shape_style(i)["has_fill"])
    keys = ("fill", "line", "line_width")
    was = [layer.shape_style(made)[key] for key in keys]
    wm.set_draw(line_width=0.09, line_color=BLUE, fill_color=BLUE)
    assert wm.redo_last(**adjusted) == "FINISHED"
    assert [layers.active.shape_style(made)[key] for key in keys] == was, (idname, was, layers.active.shape_style(made))
    # What its panel set is kept for the next one, all the same.
    if idname == "draw.fill_bucket":
        ops.mesh.primitive_circle_add(x="1.2", width="0.5", height="0.5")
        assert ops.draw.fill_bucket(x=str(960 + 648), y="540") == FIN
        assert "'close_gaps', '3" in str(wm.last_operation()) or "'close_gaps': '3" in str(wm.last_operation()), wm.last_operation()

print("adjust keeps brush tests passed")
