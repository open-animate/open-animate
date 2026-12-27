"""Trim at Line Art (gpu/line_art_trim.hh): on a vector layer the Draw tool's line is cut where it crosses the Line Art
layers' lines, and stays in the area most of it was drawn in: every pass inside, each a line of its own, ending in the
line art's line with its round cap not past the far side. What is left is ordinary points: no clipping when drawn.
Small gaps count as closed, loose lines don't cut. Adjust Last Operation can put the whole line back, Trim to Line Art
does the same to lines there already, and Thin to Fit narrows a line that pokes out sideways.

Run with:  OpenAnimate --background --python tests/test_trim_line_art.py
"""

import math

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
PX = 2.0 / 1080.0


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def brush(width=4.0, trim=False, thin=False):
    ops.draw.preset_load(name="Ink")
    wm.set_draw(line_width=width * PX, line_color=(0.0, 0.2, 1.0, 1.0), stay_inside_line_art=trim, trim_thin=thin)
    for k, v in {"dynamics": "{}", "spacing": 0.1, "drawStartTaper": 0.0, "drawEndTaper": 0.0, "stabilizeWindow": 0}.items():
        tool(k, v)


def samples(points):
    return ";".join("%r,%r,1.0,%r" % (x * PX, y * PX, 0.012 * i) for i, (x, y) in enumerate(points))


def stroke(points, **kw):
    assert ops.draw.stroke(samples=samples(points), pixel=PX, **kw) == {"FINISHED"}


def along(*corners, step=5.0):
    out = [corners[0]]
    for (x0, y0), (x1, y1) in zip(corners, corners[1:]):
        n = max(int(math.hypot(x1 - x0, y1 - y0) / step), 1)
        out += [(x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * i / n) for i in range(1, n + 1)]
    return out


# The line art: a box of lines 4 pixels wide, their middles at x 100 and 300, y -100 and 100.
BOX = along((200, -100), (300, -100), (300, 100), (100, 100), (100, -100), (200, -100), (210, -100))


def fresh(art=(BOX,), art_width=4.0, line_art=True):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new() == {"FINISHED"}
    box = oanim.data.layers.active
    brush(art_width)
    for line in art:
        stroke(line)
    box.line_art = line_art
    assert ops.layer.new() == {"FINISHED"}
    return oanim.data.layers.active, box


def lines(layer):
    """Each shape's points in order, in pixels."""
    points = [(p[0] / PX, p[1] / PX) for p in layer.points]
    return [[points[i] for i in layer.curve_points(c)] for c in range(layer.curve_count)]


def near(a, b, most=1.2):
    return abs(a - b) <= most


ACROSS = along((150, 0), (400, 0))

# --- Off: whole -------------------------------------------------------------------------------------------------------
layer, box = fresh()
brush(4, trim=False)
stroke(ACROSS)
assert near(max(x for x, y in lines(layer)[0]), 400), lines(layer)

# --- On: it ends in the middle of the line art's line, and isn't clipped as it is drawn -------------------------------
layer, box = fresh()
brush(4, trim=True)
stroke(ACROSS)
assert len(lines(layer)) == 1
ends = [x for x, y in lines(layer)[0]]
assert near(min(ends), 150) and near(max(ends), 300), ends
assert layer.shape_brush(0)["stayInsideLineArt"] is False
# It stays as it was cut when the line art moves.
box.location_x = 0.3
assert near(max(x for x, y in lines(layer)[0]), 300)

# --- A start a little outside goes too: the area is the one most of the line is in ------------------------------------
layer, box = fresh()
brush(4, trim=True)
stroke(along((80, 0), (320, 0)))
ends = [x for x, y in lines(layer)[0]]
assert near(min(ends), 100) and near(max(ends), 300), ends

# --- A zigzag keeps every pass inside, each a shape of its own, in one undo step --------------------------------------
layer, box = fresh()
brush(4, trim=True)
stroke(along((150, -60), (360, -40), (150, -20), (360, 0), (150, 20), (360, 40), (150, 60)))
assert len(lines(layer)) == 4 and layer.shape_count == 4, (len(lines(layer)), layer.shape_count)
assert all(x < 301.2 for line in lines(layer) for x, y in line)
ops.ed.undo()
layer = oanim.data.layers.active
assert layer.shape_count == 0, "one step"

# --- Begun inside, it stays inside however far it runs on; begun outside and mostly there, what is outside stays -------
layer, box = fresh()
brush(4, trim=True)
stroke(along((250, 0), (600, 0)))
assert near(min(x for x, y in lines(layer)[0]), 250) and near(max(x for x, y in lines(layer)[0]), 300), lines(layer)
layer, box = fresh()
brush(4, trim=True)
stroke(along((600, 0), (250, 0)))
assert near(min(x for x, y in lines(layer)[0]), 300) and near(max(x for x, y in lines(layer)[0]), 600), lines(layer)

# --- A wide line's round end stops at the line art's far side (302) ----------------------------------------------------
layer, box = fresh()
brush(30, trim=True)
stroke(ACROSS)
assert near(max(x for x, y in lines(layer)[0]), 302 - 15, 1.5), lines(layer)

# --- Kept whole: outside every area, and with no line art -------------------------------------------------------------
layer, box = fresh()
brush(4, trim=True)
stroke(along((350, 0), (500, 0)))
assert near(min(x for x, y in lines(layer)[0]), 350) and near(max(x for x, y in lines(layer)[0]), 500)
layer, box = fresh(line_art=False)
brush(4, trim=True)
stroke(ACROSS)
assert near(max(x for x, y in lines(layer)[0]), 400)
# Hidden line art isn't any.
layer, box = fresh()
box.visible = False
brush(4, trim=True)
stroke(ACROSS)
assert near(max(x for x, y in lines(layer)[0]), 400)

# --- A loose line inside doesn't cut -----------------------------------------------------------------------------------
layer, box = fresh(art=(BOX, along((200, -50), (200, 50))))
brush(4, trim=True)
stroke(ACROSS)
assert len(lines(layer)) == 1
ends = [x for x, y in lines(layer)[0]]
assert near(min(ends), 150) and near(max(ends), 300), ends

# --- A gap up to 12 pixels counts as closed, a wide one doesn't -------------------------------------------------------
for gap, end in ((8, 300), (60, 400)):
    h = gap / 2 + 2  # its ends' round caps reach 2 pixels into it
    layer, box = fresh(art=(along((300, h), (300, 100), (100, 100), (100, -100), (300, -100), (300, -h)),))
    brush(4, trim=True)
    stroke(ACROSS)
    assert near(max(x for x, y in lines(layer)[0]), end, 3), (gap, lines(layer))

# --- Line art on a layer moved, turned and scaled: cut where it shows -------------------------------------------------
layer, box = fresh()
box.location_x = 50 * PX
box.scale_x = 1.5
brush(4, trim=True)
stroke(along((250, 0), (600, 0)))
assert near(max(x for x, y in lines(layer)[0]), 500), lines(layer)
# And drawn on such a layer.
layer, box = fresh()
layer.location_x = 50 * PX
brush(4, trim=True)
stroke(ACROSS)
assert near(max(x for x, y in lines(layer)[0]), 250), lines(layer)

# --- A raster layer's lines ---------------------------------------------------------------------------------------------
ops.wm.read_homefile(confirmed="1")
oanim.data.document.frame_current = 0
assert ops.layer.new_raster() == {"FINISHED"}
art = oanim.data.layers.active
for x0, y0, x1, y1 in ((100, -100, 300, -96), (100, 96, 300, 100), (100, -100, 104, 100), (296, -100, 300, 100)):
    _oanim.layer_raster_fill(art.id, x0, y0, x1, y1, 0.0, 0.0, 0.0, 1.0)
art.line_art = True
assert ops.layer.new() == {"FINISHED"}
layer = oanim.data.layers.active
brush(4, trim=True)
stroke(ACROSS)
assert near(max(x for x, y in lines(layer)[0]), 298), lines(layer)

# --- draw.stroke's own trim= wins over the tool's --------------------------------------------------------------------
layer, box = fresh()
brush(4, trim=True)
stroke(ACROSS, trim="0")
assert near(max(x for x, y in lines(layer)[0]), 400)
brush(4, trim=False)
stroke(ACROSS, trim="1")
assert near(max(x for x, y in lines(layer)[1]), 300)

# --- The cut end keeps the pen's data and the line's width there ------------------------------------------------------
layer, box = fresh()
brush(4, trim=True)
rows = ["%r,%r,%r,%r" % (x * PX, y * PX, 0.2 + 0.6 * i / (len(ACROSS) - 1), 0.012 * i) for i, (x, y) in enumerate(ACROSS)]
assert ops.draw.stroke(samples=";".join(rows), pixel=PX) == {"FINISHED"}
places = [p[0] for p in layer.points]
pressure = _oanim.layer_point_pen_data(layer.id, places.index(max(places)))["pressure"]
assert abs(pressure - (0.2 + 0.6 * 0.6)) < 0.02, pressure

# --- A stroke closed and filled, cut, is lines and no fill ------------------------------------------------------------
LOOP = [(300 + 50 * math.cos(a / 40 * 2 * math.pi) - 20, 50 * math.sin(a / 40 * 2 * math.pi)) for a in range(41)]
layer, box = fresh()
brush(4, trim=True)
wm.set_draw(fill=True)
stroke(LOOP)
assert layer.shape_count >= 1 and not any(layer.shape_style(i)["has_fill"] for i in range(layer.shape_count))
assert all(x < 301.5 for line in lines(layer) for x, y in line)
stroke([(x - 80, y) for x, y in LOOP])
assert layer.shape_style(layer.shape_count - 1)["has_fill"], "one that isn't cut fills as ever"
wm.set_draw(fill=False)

# --- Hold to Shape ----------------------------------------------------------------------------------------------------
layer, box = fresh()
brush(4, trim=True)
assert ops.draw.quick_shape(shape="LINE", a="%r,0" % (150 * PX), b="%r,0" % (400 * PX), line_width=4 * PX) == {"FINISHED"}
assert near(max(x for x, y in lines(layer)[0]), 300)
assert wm.last_operation()[1]["line_art"] == "1", "its panel shows Trim at Line Art"
# Adjust Last Operation: off, the whole line; on again, cut.
assert wm.redo_last(trim="0") == "FINISHED"
layer = oanim.data.layers.active
assert near(max(x for x, y in lines(layer)[0]), 400)
assert wm.redo_last(trim="1") == "FINISHED"
layer = oanim.data.layers.active
assert near(max(x for x, y in lines(layer)[0]), 300)

# --- Trim to Line Art on lines there already, and the old setting off them --------------------------------------------
layer, box = fresh()
brush(4)
stroke(ACROSS)
stroke(along((150, 50), (400, 50)))
assert ops.mesh.select_all() == {"FINISHED"}
assert ops.brush.setting_set(setting="stayInsideLineArt", value="1") == {"FINISHED"}
assert layer.shape_brush(0)["stayInsideLineArt"] is True
assert ops.mesh.trim_to_line_art() == {"FINISHED"}
assert [near(max(x for x, y in line), 300) for line in lines(layer)] == [True, True], lines(layer)
assert not any(layer.shape_brush(i)["stayInsideLineArt"] for i in range(layer.shape_count))
assert ops.mesh.trim_to_line_art() == {"CANCELLED"}, "nothing left to cut"
ops.ed.undo()
layer = oanim.data.layers.active
assert near(max(x for x, y in lines(layer)[0]), 400) and layer.shape_brush(0)["stayInsideLineArt"] is True, "one step"
# Only the lines picked.
layer, box = fresh()
brush(4)
stroke(ACROSS)
stroke(along((150, 50), (400, 50)))
ops.mesh.select_none()
layer.select_points(layer.curve_points(0))
assert ops.mesh.trim_to_line_art() == {"FINISHED"}
assert near(max(x for x, y in lines(layer)[0]), 300) and near(max(x for x, y in lines(layer)[1]), 400), lines(layer)

# --- Thin to Fit: a wide line along the box's side is narrowed, not cut -----------------------------------------------
for thin in (False, True):
    layer, box = fresh()
    brush(30, trim=True, thin=thin)
    stroke(along((292, -60), (292, 60)))
    assert len(lines(layer)) == 1
    out = [x / PX + r * 15 for x, y, r in layer.shape_widths(0)]
    ys = [y / PX for x, y, r in layer.shape_widths(0)]
    assert near(min(ys), -60, 2) and near(max(ys), 60, 2), ys
    if thin:
        assert max(out) < 303.5, out
    else:
        assert max(out) > 306, out

# What runs on into another box's line isn't left behind there as a sliver.
BOX2 = [(x + 300, y) for x, y in BOX]
layer, box = fresh(art=(BOX, BOX2))
brush(30, trim=True, thin=True)
stroke(along((150, 0), (400, 0)))
assert len(lines(layer)) == 1 and max(x for x, y in lines(layer)[0]) < 303, lines(layer)
# (One so wide that the line would fit in it whole.)
layer, box = fresh(art=(BOX, BOX2), art_width=60)
brush(30, trim=True, thin=True)
stroke(along((150, 0), (430, 0)))
assert len(lines(layer)) == 1 and max(x for x, y in lines(layer)[0]) < 332, lines(layer)

# --- Edit Frame 0: line art moved by the frame shown, cut where it is seen there --------------------------------------
layer, box = fresh()
oanim.data.document.frame_current = 10
box.location_x = 100 * PX
assert ops.anim.keyframe_insert() == {"FINISHED"}
wm.set_edit_mode("EDIT_FRAME_0")
brush(4, trim=True)
stroke(along((250, 0), (500, 0)))
assert near(max(x for x, y in lines(layer)[0]), 400), (lines(layer), box.location_x / PX)
# Line art whose own points are posed there, too.
oanim.data.document.frame_current = 0
layer, box = fresh()
oanim.data.document.frame_current = 10
wm.set_edit_mode("POSE")
for i, p in enumerate(box.points):
    if p[0] > 200 * PX:
        box.set_point(i, (p[0] + 60 * PX, p[1]))
wm.set_edit_mode("EDIT_FRAME_0")
brush(4, trim=True)
stroke(along((250, 0), (500, 0)))
assert near(max(x for x, y in lines(layer)[0]), 360), lines(layer)
oanim.data.document.frame_current = 0

# --- A frame-by-frame layer's drawing --------------------------------------------------------------------------------
layer, box = fresh()
oanim.data.document.frame_current = 5
assert ops.layer.new_fbf_vector() == {"FINISHED"}
brush(4, trim=True)
stroke(ACROSS)
assert near(max(x for x, y in lines(oanim.data.layers.active)[0]), 300), lines(oanim.data.layers.active)

# --- Trimmed already: nothing to cut, and nothing changed -----------------------------------------------------------------
# (Where the line was hidden before, points went in all the same, with no undo step.)
for blob in ([(0.8508434880055309, -0.19322522726649255), (0.7364712557584527, 0.029211741546099956),
              (0.5140337291093574, 0.1810777513512476), (0.3207284923816289, 7.925420008697559e-05),
              (0.24660359489175326, -0.1932271919280607), (0.2975139737986062, -0.4097503341379751),
              (0.5140382821400474, -0.48163267065307114), (0.8534839744889686, -0.5326653698094367)],
             [(0.7998359040601928, -0.06352674709754058), (0.4353618202457296, 0.23631135769672518),
              (0.1355230212730299, 0.4252951992311936), (-0.3681041951534616, 0.4400967151048262),
              (-0.3640670295697612, -0.06353041730418013), (-0.4293774146357695, -0.6284393536536803),
              (0.13553128473863887, -0.6504730386823446), (0.5407711989160993, -0.46876270945974813)]):
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new()
    walls = oanim.data.layers.active
    walls.add_curve([(-0.5, -0.5), (0.5, -0.5), (0.5, 0.5), (-0.5, 0.5)], closed=True)
    walls.line_art = True
    ops.layer.new()
    trimmed = oanim.data.layers.active
    trimmed.add_curve(blob, closed=True, fill=True)
    ops.mesh.select_all()
    results = []
    for _ in range(4):
        before = [tuple(p[:2]) for p in trimmed.points]
        results.append(ops.mesh.trim_to_line_art())
        if results[-1] == {"CANCELLED"}:
            assert [tuple(p[:2]) for p in trimmed.points] == before, "nothing to cut, but points went in"
    assert {"CANCELLED"} in results, results

# --- Thin to Fit once more, on a line narrowed already: "finished" only where something changed ---------------------------
for width, line in ((100, ((250, 20), (270, 20))), (60, ((240, 20), (150, -80))), (30, ((190, -70), (130, -90)))):
    layer, box = fresh()
    brush(width, trim=True, thin=True)
    stroke(along(*line))
    ops.mesh.select_all()
    results = []
    for _ in range(4):
        before = [tuple(p) for p in layer.points], [tuple(p) for p in layer.shape_widths(0)]
        results.append(ops.mesh.trim_to_line_art(thin="1"))
        after = [tuple(p) for p in layer.points], [tuple(p) for p in layer.shape_widths(0)]
        assert (results[-1] == {"FINISHED"}) == (before != after), (line, results)

# --- A line bent by a bone off frame 0: cut where it shows, at the line art where that shows --------------------------------
for deform in ("LAYER", "POINTS", "CURVE"):
    for frame in (0, 8):
        assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
        layers, doc = oanim.data.layers, oanim.data.document
        doc.auto_key = True
        ops.layer.select_none()
        ops.layer.new_bone()
        layers.active.name = "Rig"
        ops.armature.bone_add(name="B", head_x="0", head_y="-0.5", tail_x="0", tail_y="0.5")
        ops.layer.new()
        layers.active.name = "Line"
        if layers["Line"].parent is None:
            ops.layer.move_to_group(group=str(layers["Rig"].id))
        layers["Line"].add_curve([(-0.3, 0), (0, 0), (0.4, 0), (0.9, 0)])
        layers["Line"].set_shape_style(0, has_fill=False)
        layers.active = layers["Line"]
        assert ops.layer.parent_bone_set(bone="B", deform=deform) == {"FINISHED"}
        ops.layer.select_none()
        ops.layer.new()
        layers.active.name = "Art"
        layers["Art"].add_primitive("BOX", [(-0.5, -0.5), (0.5, 0.5)], fill=False)
        layers["Art"].line_art = True
        doc.frame_current = 8
        layers["Rig"].bone_set("B", position=(0.2, -0.5))
        doc.frame_current = frame
        layers.active = layers["Line"]
        ops.mesh.select_all()
        mode = doc.frame_current, wm.undo_history()[1]
        assert ops.mesh.trim_to_line_art() == {"FINISHED"}
        end = max(p[0] for p in layers["Line"].shown()[0])
        assert abs(end - 0.5) < 0.02, (deform, frame, end)
        assert doc.frame_current == frame and wm.undo_history()[1] == mode[1] + 1

# --- Thin to Fit narrows the line on its keyed frames too, points it already had and those put in alike -----------------
RING = [(189 * math.cos(k * math.pi / 29.5), 189 * math.sin(k * math.pi / 29.5)) for k in range(60)]
for how in ("main timeline", "action", "Edit Frame 0"):
    for whole in (True, False):
        ops.wm.read_homefile(confirmed="1")
        doc.auto_key = True
        ops.layer.select_none()
        ops.layer.new_bone()
        layers.active.name = "Rig"
        ops.armature.bone_add(name="B", head_x="-0.6", head_y="0", tail_x="0", tail_y="0")
        ops.layer.new()
        layers.active.name = "Line"
        if layers["Line"].parent is None:
            ops.layer.move_to_group(group=str(layers["Rig"].id))
        layers.active = layers["Line"]
        layers["Line"].key_whole_drawing = whole
        ops.draw.preset_load(name="Mouse")
        wm.set_draw(line_width=0.06, stabilize_window=0, weld=False, fill=False, stay_inside_line_art=False)
        stroke([((0.6 - 1.161 * t / 40) / PX, (0.111 - 0.304 * t / 40) / PX) for t in range(41)])
        ops.layer.select_none()
        ops.layer.new()
        layers.active.name = "Art"
        wm.set_draw(line_width=0.02, weld=True)
        stroke(RING)
        layers["Art"].line_art = True
        layers.active = layers["Rig"]
        if how == "action":
            ops.anim.action_new(name="Act")
        layers.active = layers["Line"]
        doc.frame_current = 12
        ops.mesh.select_all()
        assert ops.mesh.translate(move_x="0.1", move_y="0") == {"FINISHED"}
        if how != "Edit Frame 0":
            doc.frame_current = 0
        else:
            ops.mesh.translate(move_x="-0.1", move_y="0")
            assert wm.set_edit_mode("EDIT_FRAME_0") is not False
        if how == "action":
            layers.active = layers["Rig"]
            ops.anim.action_set(name="")
            layers.active = layers["Line"]
        ops.mesh.select_all()
        assert ops.mesh.trim_to_line_art(thin="1") == {"FINISHED"}
        wm.set_edit_mode("POSE")
        doc.frame_current = 0
        rest = list(layers["Line"].radii)
        assert min(rest) < 0.7 * max(rest), (how, whole, "nothing thinned", rest)
        if how == "action":
            layers.active = layers["Rig"]
            ops.anim.action_set(name="Act")
        doc.frame_current = 12
        there = list(layers["Line"].radii)
        assert all(abs(a - b) < 1e-3 for a, b in zip(rest, there)), (how, whole, "thinned on frame 0", rest, "and on 12", there)

# --- So does an eraser across a filled shape's line, whose points either side of the thinned ones stay wide -------------------
for whole in (True, False):
    ops.wm.read_homefile(confirmed="1")
    doc.auto_key = True
    ops.layer.new()
    box = layers.active
    box.add_primitive("BOX", [(-0.5, -0.5), (0.5, 0.5)], fill=True)
    box.set_shape_style(0, has_fill=True, has_outline=True, line_width=0.12)
    box.key_whole_drawing = whole
    doc.frame_current = 12
    ops.mesh.select_all()
    assert ops.mesh.translate(move_x="0.1", move_y="0") == {"FINISHED"}
    assert ops.mesh.radius_scale(factor="2") == {"FINISHED"}
    doc.frame_current = 0
    ops.mesh.select_none()
    ops.wm.tool_draw(mode="STROKE_ERASER")
    wm.set_draw(fill_size=0.16, erase="LINES", erase_line="TOUCHED", erase_ends="ERASER_EDGE")
    stroke([((-0.2 + 0.4 * t / 30) / PX, (0.40 + 0.24 * t / 30) / PX) for t in range(31)])
    rest = list(box.radii)
    assert min(rest) < 0.9, (whole, "nothing thinned", rest)
    doc.frame_current = 12
    there = list(box.radii)
    assert all(abs(2 * a - b) < 2e-2 for a, b in zip(rest, there)), (whole, "twice as wide on 12", rest, there)

print("test_trim_line_art: all passed")
