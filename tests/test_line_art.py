"""Line Art (gpu/line_art.hh): a layer's Line Art toggle marks its lines as line art, and a brush with Stay Inside Line
Art paints a raster layer only inside the area those lines close around where its stroke starts: grown a pixel into
the lines, open (everything outside too) where it isn't closed. Raster line art counts where it is at least half
opaque, vector line art at its lines' width; hidden layers don't count. Painting as it is drawn comes out as painting
at once, and the toggle is saved with the file.

Run with:  OpenAnimate --background --python tests/test_line_art.py
"""

import os
import tempfile

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def brush(ps, inside=True, width_px=20.0):
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    wm.set_draw(line_width=width_px * ps, line_color=(0.0, 0.2, 1.0, 1.0))
    for k, v in {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "antiAliasPx": 0.0, "flow": 1.0, "jitter": 0.0,
                 "roundness": 1.0, "rendering": 2, "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0,
                 "stabilizeWindow": 0, "rasterMode": 0, "waterEdge": 0, "stayInsideLineArt": int(inside)}.items():
        tool(k, v)


def stroke(points, ps, live=False):
    rows = ["%r,%r,1.0,%r" % (x * ps, y * ps, 0.012 * i) for i, (x, y) in enumerate(points)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps, live="1" if live else "0") == {"FINISHED"}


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


def alpha(layer, ps, x, y):
    return layer.raster_pixel((x + 0.5) * ps, (y + 0.5) * ps)[3]


# A box of lines 4 pixels thick: x 100 to 300, y -100 to 100. Inside it: x 104 to 295, y -96 to 95.
def raster_box(layer, thickness=4, a=1.0):
    for x0, y0, x1, y1 in ((100, -100, 300, -100 + thickness), (100, 100 - thickness, 300, 100),
                           (100, -100, 100 + thickness, 100), (300 - thickness, -100, 300, 100)):
        _oanim.layer_raster_fill(layer.id, x0, y0, x1, y1, 0.0, 0.0, 0.0, a)


def fresh(line_art=True, kind="raster", visible=True, a=1.0):
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    ps = 2.0 / doc.height
    if kind == "raster":
        assert ops.layer.new_raster() == {"FINISHED"}
        art = oanim.data.layers.active
        raster_box(art, a=a)
    else:
        assert ops.layer.new() == {"FINISHED"}
        art = oanim.data.layers.active
        brush(ps, inside=False, width_px=4.0)
        loop = ([(100.0 + 5.0 * i, -98.0) for i in range(41)] + [(298.0, -98.0 + 5.0 * i) for i in range(1, 40)] +
                [(298.0 - 5.0 * i, 98.0) for i in range(41)] + [(100.0, 98.0 - 5.0 * i) for i in range(1, 40)] +
                [(100.0 + 5.0 * i, -98.0) for i in range(10)])
        stroke(loop, ps)
    art.line_art = line_art
    art.visible = visible
    assert ops.layer.new_raster() == {"FINISHED"}
    return oanim.data.layers.active, art, ps


ACROSS = [(150.0 + 5.0 * i, 0.5) for i in range(51)]  # from inside the box to 400, through its right side

# --- Without the brush setting, or with no line art: it paints across --------------------------------------------------
for line_art, inside in ((True, False), (False, True)):
    layer, art, ps = fresh(line_art)
    brush(ps, inside)
    stroke(ACROSS, ps)
    assert alpha(layer, ps, 200, 0) == 1.0 and alpha(layer, ps, 350, 0) == 1.0, (line_art, inside)

# --- Inside the box: stops at its side, a pixel into it ------------------------------------------------------------------
layer, art, ps = fresh()
assert art.line_art
brush(ps)
stroke(ACROSS, ps)
assert alpha(layer, ps, 200, 0) == 1.0 and alpha(layer, ps, 295, 0) == 1.0
assert alpha(layer, ps, 296, 0) == 1.0, "grown a pixel into the line"
assert alpha(layer, ps, 297, 0) == 0.0 and alpha(layer, ps, 350, 0) == 0.0, "stopped at the line"
at_once = [alpha(layer, ps, x, y) for x in range(140, 420, 3) for y in range(-12, 12, 3)]
# Painted as it is drawn: the same.
layer, art, ps = fresh()
brush(ps)
stroke(ACROSS, ps, live=True)
assert [alpha(layer, ps, x, y) for x in range(140, 420, 3) for y in range(-12, 12, 3)] == at_once

# --- Starting outside: everything but the inside (the area is open) -----------------------------------------------------
layer, art, ps = fresh()
brush(ps)
stroke(list(reversed(ACROSS)), ps)
assert alpha(layer, ps, 350, 0) == 1.0 and alpha(layer, ps, 303, 0) == 1.0
assert alpha(layer, ps, 200, 0) == 0.0 and alpha(layer, ps, 294, 0) == 0.0
# Open, it is inside past the window too (the camera's frame half as wide again each way: 1440 pixels out).
layer, art, ps = fresh()
brush(ps)
stroke([(420.0 + 10.0 * i, 0.5) for i in range(130)], ps)
assert alpha(layer, ps, 600, 0) == 1.0 and alpha(layer, ps, 1650, 0) == 1.0, alpha(layer, ps, 1650, 0)

# --- Starting on a line: the nearest pixel off it, within 3 --------------------------------------------------------------
layer, art, ps = fresh()
brush(ps)
stroke([(102.0 - 2.0 * i, 0.5) for i in range(40)], ps)
# 104 (inside, 2 away) is nearer than 99 (outside, 3 away): the inside, though the line runs out of the box.
assert alpha(layer, ps, 104, 0) == 1.0 and alpha(layer, ps, 103, 0) == 1.0
assert alpha(layer, ps, 98, 0) == 0.0 and alpha(layer, ps, 60, 0) == 0.0

# --- Faint lines (under half opaque) aren't walls; hidden line art doesn't count -----------------------------------------
for kw in ({"a": 0.4}, {"visible": False}):
    layer, art, ps = fresh(**kw)
    brush(ps)
    stroke(ACROSS, ps)
    assert alpha(layer, ps, 350, 0) == 1.0, kw

# --- Vector line art: its lines at their width -------------------------------------------------------------------------
layer, art, ps = fresh(kind="vector")
brush(ps)
stroke(ACROSS, ps)
assert alpha(layer, ps, 200, 0) == 1.0 and alpha(layer, ps, 285, 0) == 1.0
assert alpha(layer, ps, 302, 0) == 0.0 and alpha(layer, ps, 350, 0) == 0.0

# --- On a vector layer: a Traced line is painted as its picture, clipped the same way ---------------------------------
def vector_line(points, **kw):
    layer, art, ps = fresh(**kw)
    assert ops.layer.delete() == {"FINISHED"}
    assert ops.layer.new() == {"FINISHED"}
    layer = oanim.data.layers.active
    brush(ps)
    old_line(points, ps)
    pictures = _oanim.traced_line_pictures(layer.id)
    return layer, art, ps, pictures


def picture_alpha(x, y):
    return _oanim.traced_line_picture_pixel(0, x, y)[3]


layer, art, ps, pictures = vector_line(ACROSS)
assert len(pictures) == 1, pictures
assert [round(picture_alpha(x, y), 3) for x in range(140, 420, 3) for y in range(-12, 12, 3)] == \
    [round(a, 3) for a in at_once], "as on a raster layer"
# Kept while the line art is as it was; painted again, clipped where it now is, once it moves.
assert _oanim.traced_line_pictures(layer.id) == pictures, "kept"
art.location_x = 20.0 * ps
moved = _oanim.traced_line_pictures(layer.id)
assert moved != pictures, "painted again"
assert picture_alpha(310, 0) == 1.0 and picture_alpha(317, 0) == 0.0, (picture_alpha(310, 0), picture_alpha(317, 0))
# Hidden line art: not clipped.
art.visible = False
assert picture_alpha(350, 0) == 0.0
_oanim.traced_line_pictures(layer.id)
assert picture_alpha(350, 0) == 1.0, "hidden line art doesn't count"
# Starting outside: everything but the inside.
layer, art, ps, pictures = vector_line(list(reversed(ACROSS)))
assert picture_alpha(350, 0) == 1.0 and picture_alpha(200, 0) == 0.0
# A vector layer's own lines don't wall in its own, though it is line art.
layer, art, ps = fresh(kind="vector")
assert ops.layer.delete() == {"FINISHED"}
oanim.data.layers.active = art
brush(ps)
old_line(ACROSS, ps)
_oanim.traced_line_pictures(art.id)
assert picture_alpha(200, 0) == 1.0 and picture_alpha(350, 0) == 1.0, "not walled in by its own lines"
# Nor by the line being drawn on it: the box on another layer walls it in as ever.
layer, art, ps = fresh()
assert ops.layer.delete() == {"FINISHED"}
assert ops.layer.new() == {"FINISHED"}
layer = oanim.data.layers.active
layer.line_art = True
brush(ps)
old_line(ACROSS, ps)
_oanim.traced_line_pictures(layer.id)
assert picture_alpha(200, 0) == 1.0 and picture_alpha(350, 0) == 0.0, (picture_alpha(200, 0), picture_alpha(350, 0))

# --- Saved with the file ----------------------------------------------------------------------------------------------
layer, art, ps = fresh()
name = art.name
path = os.path.join(tempfile.mkdtemp(), "line_art.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
assert [l for l in oanim.data.layers if l.name == name][0].line_art

# --- The Draw tool's own (its Options), for every brush: a preset's is never read; each line keeps the one it took -----
layer, art, ps = fresh()
brush(ps, inside=False)
wm.set_draw(stay_inside_line_art=True)
assert wm.draw_settings()["stay_inside_line_art"] is True
stroke(ACROSS, ps)
assert alpha(layer, ps, 200, 0) == 1.0 and alpha(layer, ps, 350, 0) == 0.0, "the tool's setting clips any brush"
layer, art, ps = fresh()
ops.draw.preset_load(name="Ink")  # the preset's own setting (off) isn't read
tool("stabilizeWindow", 0)
stroke(ACROSS, ps)
assert alpha(layer, ps, 350, 0) == 0.0, "still the tool's after loading a preset"
wm.set_draw(stay_inside_line_art=False)
layer, art, ps = fresh()
stroke(ACROSS, ps)
assert alpha(layer, ps, 350, 0) == 1.0, "off, it paints across"
# A vector line never takes it; one that has it from before keeps it through the tool's changes and a preset given to it.
layer, art, ps = fresh()
ops.layer.delete()
assert ops.layer.new() == {"FINISHED"}
vector = oanim.data.layers.active
brush(ps)
stroke(ACROSS, ps)
assert vector.shape_brush(0)["stayInsideLineArt"] is False
ops.ed.undo()
vector = oanim.data.layers.active
old_line(ACROSS, ps)
assert vector.shape_brush(0)["stayInsideLineArt"] is True
wm.set_draw(stay_inside_line_art=False)
assert vector.shape_brush(0)["stayInsideLineArt"] is True, "the line keeps its own"
assert ops.mesh.select_all() == {"FINISHED"}
assert ops.brush.preset_load(preset="Ink", library="1") == {"FINISHED"}
assert vector.shape_brush(0)["stayInsideLineArt"] is True, "a preset given to the line leaves its setting"
assert ops.brush.setting_set(setting="stayInsideLineArt", value="0") == {"FINISHED"}
assert vector.shape_brush(0)["stayInsideLineArt"] is False, "set for the selected lines"

# --- Line art in a hidden group, like line art hidden itself, clips nothing -------------------------------------------------
for hidden in ("", "its own eye", "its group's"):
    layer, art, ps = fresh()
    ops.layer.select_none()
    oanim.data.layers.active = art
    assert ops.layer.group() == {"FINISHED"}
    group = oanim.data.layers.active
    if hidden:
        (group if hidden == "its group's" else art).visible = False
    ops.layer.select_none()
    oanim.data.layers.active = layer
    brush(ps)
    wm.set_draw(stay_inside_line_art=True)
    stroke(ACROSS, ps)
    assert alpha(layer, ps, 200, 0) == 1.0, hidden
    assert alpha(layer, ps, 350, 0) == (1.0 if hidden else 0.0), ("line art hidden by", hidden, alpha(layer, ps, 350, 0))
    wm.set_draw(stay_inside_line_art=False)

# --- In one hidden group with the line it holds, line art still does: the group may be drawn yet, as a mask ----------------
layer, art, ps = fresh()
ops.layer.select_none()
assert ops.layer.new() == {"FINISHED"}
vector = oanim.data.layers.active
brush(ps)
old_line(ACROSS, ps)
art.select = vector.select = True
assert ops.layer.group() == {"FINISHED"}
group = oanim.data.layers.active
assert group.id not in (art.id, vector.id)
oanim.data.layers.active = vector
for shown in (True, False):
    group.visible = shown
    _oanim.traced_line_pictures(vector.id)
    assert picture_alpha(200, 0) > 0.99 and picture_alpha(350, 0) == 0.0, ("group shown", shown, picture_alpha(350, 0))
art.visible = False
_oanim.traced_line_pictures(vector.id)
assert picture_alpha(350, 0) > 0.99, "line art hidden by its own eye clips nothing there either"

# --- Wherever the lines are: far from the document's middle, and on a layer of many pixels ----------------------------------
for off, scale in ((3000, 1), (-2000, 1), (400, 4)):
    layer, art, ps = fresh(kind="vector")
    if scale != 1:
        assert ops.raster.resolution_set(percent=str(100 * scale)) == {"FINISHED"}
    art.location_x = off * ps
    brush(ps)
    stroke([(x + off, y) for x, y in ACROSS], ps)
    assert alpha(layer, ps, 200 + off, 0) == 1.0, (off, scale)
    assert alpha(layer, ps, 350 + off, 0) == 0.0, ("out of the box, off the middle by", off, "at", scale)
    # Begun outside, off to its other side: all but the inside.
    layer, art, ps = fresh(kind="vector")
    art.location_x = off * ps
    brush(ps)
    stroke([(700.0 + off - 10.0 * i, 0.5) for i in range(60)], ps)
    assert alpha(layer, ps, 600 + off, 0) == 1.0 and alpha(layer, ps, 200 + off, 0) == 0.0, (off, "begun outside")
# Two boxes too far apart for one window: the one where the camera looks counts.
for camera in (0, 20000):
    layer, art, ps = fresh(kind="vector")
    ops.layer.select_none()
    oanim.data.layers.active = art
    art.select = True
    assert ops.layer.duplicate() == {"FINISHED"}
    oanim.data.layers.active.location_x = 20000 * ps
    ops.layer.select_none()
    oanim.data.layers.active = layer
    oanim.data.camera.location_x = camera * ps
    brush(ps)
    stroke([(x + camera, y) for x, y in ACROSS], ps)
    assert alpha(layer, ps, 200 + camera, 0) == 1.0 and alpha(layer, ps, 350 + camera, 0) == 0.0, ("camera at", camera)

print("test_line_art: all passed")
