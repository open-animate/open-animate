"""Brush engine sweep fixes: a brush layer's carried stamps turn by its own Follow Stroke Direction on an animated
vector line (stamps_carried in gpu/raster_traced.cc), and a brush saved with an engine keeps its size tapers when it is
opened again, whatever its old pressure switch says (brush_from_json in io/oanim_file.cc). Wet Paint switched off stays
off through save and open and as a library preset (brush_to_json, brush_layer_from_json); on the setup frame a vector
line's Fade In brush layer lays its stamps where the raster stroke does (stamps_shown); an aligned tap on a vector layer
lays its stamp (traced_stamps_on); a wide Blend & Blur stays quick (mix_stamp, BlurBlocks).

Run with:  OpenAnimate --background --python tests/test_brush_sweep_fixes.py
"""

import json
import math
import os
import tempfile
import time

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
MULTIPLY = 1
ROOT = tempfile.mkdtemp(prefix="oanim_sweep_fixes_")
assert ops.preferences.asset_library_set(directory=os.path.join(ROOT, "lib")) == {"FINISHED"}


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def vector_doc(preset="Ink"):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new() == {"FINISHED"}
    ops.draw.preset_load(name=preset)
    return oanim.data.layers.active, 2.0 / oanim.data.document.height


def stroke(ps):
    rows = ["%r,%r,1.0,%r" % ((-200 + 5.0 * i) * ps, 0.5 * ps, 0.012 * i) for i in range(81)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}


# --- A brush layer's stamps turn with an animated line by its own Follow Stroke Direction ----------------------------
def layer_turn(base_align, layer_align):
    layer, ps = vector_doc()
    wm.set_draw(line_width=20.0 * ps, line_color=(1.0, 0.0, 0.0, 1.0))
    for k, v in {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "flow": 1.0, "jitter": 0.0, "rendering": 2,
                 "blend": 0, "stabilizeWindow": 0, "grain": 0, "taperOn": 0, "fadeOn": 0,
                 "align": int(base_align)}.items():
        tool(k, v)
    tip = {"name": "Graphite Pencil", "drawSize": 10.0 * ps, "spacing": 0.1, "falloff": 0, "flow": 1.0,
           "rendering": 2, "jitter": 0.0, "dynamics": "{}", "dualMode": MULTIPLY, "layerScale": 0.5, "engine": 5,
           "align": layer_align, "randomOrder": False, "tipOrder": 0}
    tool("dual", json.dumps(tip))
    stroke(ps)
    _oanim.traced_line_pictures(layer.id)
    a0 = [s[4] for s in _oanim.raster_traced_dual_stamps()]
    oanim.data.document.frame_current = 1
    c, s = math.cos(math.pi / 6), math.sin(math.pi / 6)
    # The whole line turned, its handles too (points alone, the line between them bends: its stamps follow that).
    handles = _oanim.layer_curve_handles(layer.id, 0)
    for i, (x, y, _sel) in enumerate(layer.points):
        layer.set_point(i, (x * c - y * s, x * s + y * c))
    for i, (_kind, h_in, h_out) in enumerate(handles):
        for side, (x, y) in (("IN", h_in), ("OUT", h_out)):
            _oanim.layer_move_handle(layer.id, 0, i, side, (x * c - y * s, x * s + y * c))
    _oanim.traced_line_pictures(layer.id)
    a1 = [st[4] for st in _oanim.raster_traced_dual_stamps()]
    assert a0 and a1, (len(a0), len(a1))
    return sum(b - a for a, b in zip(a0, a1)) / len(a0)


on_off = layer_turn(base_align=False, layer_align=True)
off_on = layer_turn(base_align=True, layer_align=False)
assert abs(on_off - math.pi / 6) < 1e-3, ("the layer's own Follow Stroke Direction turns its stamps", on_off)
assert abs(off_on) < 1e-3, ("the base's doesn't turn the layer's", off_on)

# --- Size tapers kept through save and open, the old pressure switch off (the Marker pen) ---------------------------
layer, ps = vector_doc("Marker")
wm.set_draw(line_width=20.0 * ps)
for k, v in {"stabilizeWindow": 0, "taperOn": 1, "taperKind": 0, "drawStartTaper": 0.4, "drawEndTaper": 0.3,
             "dynamics": json.dumps({"size": {"taper": {"min": 0.0, "max": 1.0}}})}.items():
    tool(k, v)
stroke(ps)
before = layer.shape_brush(0)
assert not before["drawPressure"], "the Marker's old pressure switch is off"
r0 = [s[2] for s in _oanim.traced_line_stamps(layer.id, 0)["stamps"]]
path = os.path.join(tempfile.mkdtemp(), "tapers.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {"FINISHED"}
layer = [l for l in oanim.data.layers if l.name == layer.name][0]
after = layer.shape_brush(0)
assert (after["drawStartTaper"], after["drawEndTaper"]) == (before["drawStartTaper"], before["drawEndTaper"]), (
    before["drawStartTaper"], before["drawEndTaper"], after["drawStartTaper"], after["drawEndTaper"])
r1 = [s[2] for s in _oanim.traced_line_stamps(layer.id, 0)["stamps"]]
assert r0 == r1 and r0[0] < 0.5 * max(r0), ("the tapered ends kept", r0[:3], r1[:3])

# --- Wet Paint switched off stays off: saved and opened, as a library preset, and a layer saved without the key ------
def wet_off_brush():
    ops.draw.preset_load(name="Ink")
    assert ops.brush.preset_load(preset="Ink", library="1", target="TOOL") == {"FINISHED"}
    tool("stabilizeWindow", 0)
    tool("rasterMode", 2)  # Blend: Wet Paint comes on with it ...
    tool("wetPaint", 0)  # ... and is switched off again


layer, ps = vector_doc()
wet_off_brush()
wm.set_draw(line_width=16.0 * ps)
stroke(ps)
drawn = layer.shape_brush(0)
assert drawn["wetPaint"] is False and drawn["rasterMode"] == 2, (drawn["wetPaint"], drawn["rasterMode"])
path = os.path.join(ROOT, "wet_off.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {"FINISHED"}
layer = [l for l in oanim.data.layers if l.name == layer.name][0]
assert layer.shape_brush(0)["wetPaint"] is False, "Wet Paint off came back on after save and open"
wet_off_brush()
assert ops.brush.preset_add(name="Wet Off", library="1", target="TOOL") == {"FINISHED"}
ops.preferences.brushes_reload()
preset = {p["name"]: p for p in oanim.assets.brush_presets(True)}["Wet Off"]["brush"]
assert preset["wetPaint"] is False, "Wet Paint off came back on in the library preset"
# The Watercolor Edge switched on or off leaves Color Mixing's switch as it was.
layer, ps = vector_doc()
wet_off_brush()
for edge in (1, 0, 1):
    tool("waterEdge", edge)
wm.set_draw(line_width=16.0 * ps)
stroke(ps)
drawn = layer.shape_brush(0)
assert drawn["wetPaint"] is False and drawn["waterEdge"] is True, (drawn["wetPaint"], drawn["waterEdge"])
# A brush layer as a brush with an engine saved it before Wet Paint was always written (off left out), and one from
# before Wet Paint had a switch (no engine): off, and on where it mixes.
for saved, wet in (({"engine": 5}, False), ({}, True)):
    layer, ps = vector_doc()
    wm.set_draw(line_width=16.0 * ps)
    tool("stabilizeWindow", 0)
    tool("dual", json.dumps(dict({"name": "Round (built-in)", "layerScale": 0.5, "rasterMode": 1}, **saved)))
    stroke(ps)
    got = layer.shape_brush(0)["dual"]["wetPaint"]
    assert got is wet, ("a layer saved %s reads Wet Paint %r" % ("with engine 5" if saved else "before engines", got))

# --- Brushes saved while Wet Paint was one switch over mixing and the edge open as they drew; saved now, each keeps its own
for saved, wet, edge in (
        ({"engine": 5, "wetPaint": True, "rasterMode": 1, "waterEdge": True}, True, True),
        ({"engine": 5, "wetPaint": True, "waterEdge": True}, False, True),
        ({"engine": 5, "wetPaint": True, "rasterMode": 2}, True, False),
        ({"engine": 5, "wetPaint": False, "rasterMode": 1, "waterEdge": True}, False, False),
        ({"engine": 5, "rasterMode": 1, "waterEdge": True}, False, False),
        ({"engine": 1, "rasterMode": 3, "waterEdge": True}, True, True),
        ({"engine": 1, "waterEdge": True}, False, True),
        ({"waterEdge": True}, False, True),
        ({"engine": 6, "wetPaint": False, "rasterMode": 1, "waterEdge": True}, False, True),
        ({"engine": 6, "wetPaint": True, "rasterMode": 1}, True, False)):
    layer, ps = vector_doc()
    wm.set_draw(line_width=16.0 * ps)
    tool("dual", json.dumps(dict({"name": "Round (built-in)", "layerScale": 0.5}, **saved)))
    stroke(ps)
    got = layer.shape_brush(0)["dual"]
    assert (got["wetPaint"], got["waterEdge"]) == (wet, edge), (saved, got["wetPaint"], got["waterEdge"])

# --- Fade In: on the setup frame a vector line's brush layer lays its stamps where the raster stroke does -------------
# Big layer stamps far apart round a small loop: their gaps' chords are far shorter than the arcs laid along the line.
LOOP = 45.0  # pixels


def loop_alpha():
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    ops.layer.new_raster()
    ops.raster.match_camera()
    raster = oanim.data.layers.active
    ps = raster.raster_info["pixel_size"]
    ops.draw.preset_load(name="Ink")
    assert ops.brush.preset_load(preset="Ink", library="1", target="TOOL") == {"FINISHED"}
    wm.set_draw(line_width=120.0 * ps, line_color=(0.8, 0.3, 0.1, 1.0))
    tool("animMiddle", 1)  # Fade In, the pen's own
    tool("dual", json.dumps({"name": "Round (built-in)", "engine": 5, "layerScale": 4.0, "dualMode": 0}))
    rows = ";".join("%r,%r,0.7,%r" % (LOOP * math.cos(2 * math.pi * i / 48) * ps,
                                      LOOP * math.sin(2 * math.pi * i / 48) * ps, 0.015 * i) for i in range(49))
    assert ops.draw.stroke(samples=rows, pixel=ps) == {"FINISHED"}
    seed = _oanim.raster_traced_stamps()[1]
    ops.layer.new()
    vector = oanim.data.layers.active
    tool("continuousSpray", 1)  # (Every point of the path kept: the same stamps exactly.)
    assert ops.draw.stroke(samples=rows, pixel=ps) == {"FINISHED"}
    _oanim.layer_shape_line_set(vector.id, 0, seed=seed)
    _oanim.traced_line_pictures(vector.id, True, fresh=True)
    reach = int(LOOP + 120.0 * 4.0 * 0.5 + 12)
    worst = (0.0, None, 0.0, 0.0)
    for y in range(-reach, reach + 1, 4):
        for x in range(-reach, reach + 1, 4):
            a = raster.raster_pixel((x + 0.5) * ps, (y + 0.5) * ps)[3]
            b = _oanim.traced_line_picture_pixel(-1, x, y)[3]
            if abs(a - b) > worst[0]:
                worst = (abs(a - b), (x, y), a, b)
    return worst


worst = loop_alpha()
assert worst[0] < 4 / 255, ("Fade In: the vector line's picture differs from the raster stroke's by %.3f at %r "
                            "(raster %.3f, vector %.3f)" % worst)

# --- Follow Stroke Direction on: a tap on a vector layer lays its stamp, as on a raster layer --------------------------
ops.wm.read_homefile(confirmed="1")
oanim.data.document.frame_current = 0
ops.layer.new_raster()
ops.raster.match_camera()
raster = oanim.data.layers.active
ps = raster.raster_info["pixel_size"]
ops.draw.preset_load(name="Ink")
assert ops.brush.preset_load(preset="Ink", library="1", target="TOOL") == {"FINISHED"}
wm.set_draw(line_width=34.0 * ps, line_color=(0.3, 0.5, 0.2, 1.0))
tool("shapeDynamics", 1)
tool("align", 1)
tap = "%r,%r,0.8,0.0" % (-9 * ps, 4 * ps)
assert ops.draw.stroke(samples=tap, pixel=ps) == {"FINISHED"}
on_raster = _oanim.raster_traced_stamps()[0]
assert len(on_raster) == 1 and raster.raster_pixel(-8.5 * ps, 4.5 * ps)[3] > 0.5, on_raster
ops.layer.new()
vector = oanim.data.layers.active
assert ops.draw.stroke(samples=tap, pixel=ps) == {"FINISHED"}
on_vector = _oanim.traced_line_stamps(vector.id, 0)
assert len(on_vector["stamps"]) == 1 and len(on_vector["dabs"]) == 1, (
    "an aligned tap on a vector layer lays %d stamps, %d dabs" % (len(on_vector["stamps"]), len(on_vector["dabs"])))
assert abs(on_vector["stamps"][0][2] - on_raster[0][2]) < 0.05 * on_raster[0][2], (on_vector["stamps"][0], on_raster[0])

# --- Blend & Blur at its widest Blur Radius stays quick ------------------------------------------------------------
ops.wm.read_homefile(confirmed="1")
oanim.data.document.frame_current = 0
ops.layer.new_raster()
ops.raster.match_camera()
raster = oanim.data.layers.active
ps = raster.raster_info["pixel_size"]
ops.draw.preset_load(name="Ink")
assert ops.brush.preset_load(preset="Ink", library="1", target="TOOL") == {"FINISHED"}
wm.set_draw(line_width=30.0 * ps, line_color=(0.7, 0.2, 0.4, 1.0))
tool("rasterMode", 2)
tool("rasterBlur", 20.0)  # 2000%, the slider's top: a reach of 300 pixels
rows = ";".join("%r,%r,0.1,%r" % ((-60 + 5 * i) * ps, 2.0 * ps, 0.012 * i) for i in range(25))
began = time.perf_counter()
assert ops.draw.stroke(samples=rows, pixel=ps) == {"FINISHED"}
took = time.perf_counter() - began
stamps = len(_oanim.raster_traced_stamps()[0])
assert stamps > 100, stamps
assert took < 3.0, "a 120 pixel Blend & Blur stroke at Blur Radius 2000%% took %.1f s (%d stamps)" % (took, stamps)
assert raster.raster_pixel(0.5 * ps, 2.5 * ps)[3] > 0.2, raster.raster_pixel(0.5 * ps, 2.5 * ps)

print("brush sweep fixes: ok")
