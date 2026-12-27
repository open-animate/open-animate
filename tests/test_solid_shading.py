"""Solid shading (SceneRenderer::set_solid): no line is painted on the CPU, so a Traced line that has a water edge is
drawn plain, as stamps (one set to mix is stamps in both: vector lines don't mix); a line that stays inside the line art is still painted, plain
(no mixing, water edge or dual tip), so it stays inside it, unless Clip Line Art Lines is off. Rendered paints them all
as a render does. The dot on the Rendered button counts the lines whose effects Solid leaves out
(viewport_solid_hidden).

Run with:  OpenAnimate --background --python tests/test_solid_shading.py
"""

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def brush(ps, inside=False, raster_mode=0, water_edge=0):
    ops.draw.preset_load(name="Ink")
    wm.set_draw(line_width=20.0 * ps, line_color=(0.0, 0.2, 1.0, 1.0))
    for k, v in {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "antiAliasPx": 0.0, "flow": 1.0, "jitter": 0.0,
                 "roundness": 1.0, "rendering": 2, "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0,
                 "stabilizeWindow": 0, "rasterMode": raster_mode, "waterEdge": water_edge,
                 "stayInsideLineArt": int(inside), "waterEdgeSize": 0.4, "waterEdgeOpacity": 0.1,
                 "waterEdgeDarkness": 0.5, "waterEdgeBlur": 0.2, "waterEdgeStrength": 1.0}.items():
        tool(k, v)


def stroke(points, ps):
    rows = ["%r,%r,1.0,%r" % (x * ps, y * ps, 0.012 * i) for i, (x, y) in enumerate(points)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}


def old_line(points, ps):
    """A line on the active vector layer as they were saved while Stay Inside Line Art clipped lines too: whole, and
    drawn clipped. (New ones are cut instead: test_trim_line_art.py.)"""
    wm.set_draw(stay_inside_line_art=False)
    stroke(points, ps)
    layer = oanim.data.layers.active
    ops.mesh.select_none()
    layer.select_points(layer.curve_points(layer.curve_count - 1))
    assert ops.brush.setting_set(setting="stayInsideLineArt", value="1") == {"FINISHED"}
    ops.mesh.select_none()


ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document
doc.frame_current = 0
ps = 2.0 / doc.height
# Line art: a box x 100 to 300, y -100 to 100, its lines 4 pixels thick.
assert ops.layer.new_raster() == {"FINISHED"}
art = oanim.data.layers.active
for x0, y0, x1, y1 in ((100, -100, 300, -96), (100, 96, 300, 100), (100, -100, 104, 100), (296, -100, 300, 100)):
    _oanim.layer_raster_fill(art.id, x0, y0, x1, y1, 0.0, 0.0, 0.0, 1.0)
art.line_art = True

ACROSS = [(150.0 + 5.0 * i, 0.5) for i in range(51)]  # from inside the box to 400, through its right side
assert ops.layer.new() == {"FINISHED"}
layer = oanim.data.layers.active
brush(ps, raster_mode=1)
stroke([(-300.0 + 5.0 * i, 150.0) for i in range(60)], ps)  # set to mix: vector lines don't, so plain stamps
brush(ps, water_edge=1)
stroke([(-300.0 + 5.0 * i, -150.0) for i in range(60)], ps)  # a water edge
brush(ps, water_edge=1)
old_line(ACROSS, ps)  # kept inside the line art, with a water edge too

# Rendered: the two with effects painted on the CPU; the one set to mix stays stamps.
rendered = _oanim.traced_line_pictures(layer.id)
assert len(rendered) == 2, len(rendered)
WINDOW = (140, -30, 280, 60)
rendered_inside = _oanim.traced_line_pictures_image(*WINDOW)

# Solid: only the line kept inside the line art, plain.
solid = _oanim.traced_line_pictures(layer.id, solid=True)
assert len(solid) == 1, len(solid)
assert _oanim.traced_line_picture_pixel(0, 200, 0)[3] == 1.0, "painted inside the box"
assert _oanim.traced_line_picture_pixel(0, 350, 0)[3] == 0.0, "and kept inside it"
solid_inside = _oanim.traced_line_pictures_image(*WINDOW)
assert solid_inside != rendered_inside, "without its water edge"

# Plain: as the same line with no water edge, painted as Rendered paints it.
assert ops.layer.new() == {"FINISHED"}
plain = oanim.data.layers.active
brush(ps)
old_line(ACROSS, ps)
assert len(_oanim.traced_line_pictures(plain.id)) == 1
assert _oanim.traced_line_pictures_image(*WINDOW) == solid_inside, "Solid paints it as a plain line"

# Clip Line Art Lines off: none painted.
assert _oanim.traced_line_pictures(layer.id, solid=True, solid_line_art=False) == []
# And Rendered again: as before.
assert len(_oanim.traced_line_pictures(layer.id)) == 2
assert _oanim.traced_line_pictures_image(*WINDOW) == rendered_inside

print("test_solid_shading: all passed")
