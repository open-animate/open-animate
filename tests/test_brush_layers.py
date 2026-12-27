"""Brush Layers (gpu/raster_traced.cc, data/vector.hh's BrushDual): up to three tips piled over the brush itself (the
base), each laid along the same path with its own settings and stream and combined with the layers below it by its own
Mode; Affects says whether it changes the shape, the colour or both, Colour From whether its stamps take the line's or
the sub colour, Opacity how far it takes the result, and a hidden one is left out. Several layers are saved as a list,
one as a dual tip was; a brush saved with a dual tip, its mode and Combine Colour the brush's own, opens as one layer
with them.

Run with:  OpenAnimate --background --python tests/test_brush_layers.py
"""

import json
import math
import os
import tempfile
import zipfile

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
Q = 1.0 / 255.0
MULTIPLY, SUBTRACT, NORMAL = 1, 3, 0
RED, BLUE = (1.0, 0.0, 0.0, 0.8), (0.0, 0.0, 1.0, 1.0)


def close(a, b, tolerance=1e-4):
    return abs(a - b) <= tolerance


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def fresh(layers=None, width_px=20.0):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=width_px * ps, line_color=RED, sub_color=BLUE)
    for k, v in {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "antiAliasPx": 0.0, "flow": 1.0, "jitter": 0.0,
                 "roundness": 1.0, "rendering": 2, "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0,
                 "stabilizeWindow": 0, "grain": 0, "dual": ""}.items():
        tool(k, v)
    if layers:
        tool("dual", json.dumps(layers if len(layers) > 1 else layers[0]))
    return layer, ps


def stroke(ps):
    rows = ["%r,%r,1.0,%r" % ((x * 5.0) * ps, 0.5 * ps, 0.012 * x) for x in range(41)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}


def pixel(layer, ps, x, y):
    return layer.raster_pixel((math.floor(x) + 0.5) * ps, (math.floor(y) + 0.5) * ps)


def tip(ps, size_px, **kw):
    t = {"name": "Round (built-in)", "drawSize": size_px * ps, "spacing": 0.1, "falloff": 0, "antiAliasPx": 0.0,
         "flow": 1.0, "rendering": 2, "jitter": 0.0, "dynamics": "{}"}
    t.update(kw)
    return t


_, ps = fresh()
# --- The base alone: the line, at its opacity -------------------------------------------------------------------
layer, ps = fresh()
stroke(ps)
assert close(pixel(layer, ps, 100.0, 0.5)[3], 0.8, Q) and close(pixel(layer, ps, 100.0, 8.5)[3], 0.8, Q)

# --- Two layers, each by its own mode from the bottom up -----------------------------------------------------------
# A wide Normal layer paints past the line (to 15 pixels), then a narrow Subtract one (to 3) cuts into the middle. The
# layers make the shape from their coverages (each full here), and the line's opacity (0.8) is taken once over it: the
# middle cut out, the rest of the line and the wide layer's ring past it at the line's opacity, never past it.
OPACITY = 0.8
WIDE = tip(ps, 30.0, dualMode=NORMAL)
CUT = tip(ps, 6.0, dualMode=SUBTRACT)
layer, ps = fresh([WIDE, CUT])
stroke(ps)
assert pixel(layer, ps, 100.0, 0.5)[3] < Q, pixel(layer, ps, 100.0, 0.5)
assert close(pixel(layer, ps, 100.0, 8.5)[3], OPACITY, Q), pixel(layer, ps, 100.0, 8.5)
assert close(pixel(layer, ps, 100.0, 12.5)[3], OPACITY, Q), pixel(layer, ps, 100.0, 12.5)

# Their order counts: the cut first empties the middle, then the wide layer paints it again (Normal: its own there).
layer, ps = fresh([CUT, WIDE])
stroke(ps)
assert close(pixel(layer, ps, 100.0, 0.5)[3], OPACITY, 2 * Q), pixel(layer, ps, 100.0, 0.5)

# A hidden layer is left out: the cut hidden, only the wide one shows.
layer, ps = fresh([WIDE, dict(CUT, layerHidden=True)])
stroke(ps)
assert close(pixel(layer, ps, 100.0, 0.5)[3], OPACITY, 2 * Q), pixel(layer, ps, 100.0, 0.5)

# Opacity takes the result part of the way: the cut at 50% goes half way from the line's full coverage to none.
layer, ps = fresh([WIDE, dict(CUT, layerOpacity=0.5)])
stroke(ps)
assert close(pixel(layer, ps, 100.0, 0.5)[3], 0.5 * OPACITY, 2 * Q), pixel(layer, ps, 100.0, 0.5)
# At 0% a Multiply layer changes nothing (where it lays nothing it doesn't empty the line).
layer, ps = fresh([tip(ps, 6.0, dualMode=MULTIPLY, layerOpacity=0.0)])
stroke(ps)
assert close(pixel(layer, ps, 100.0, 8.5)[3], 0.8, Q), pixel(layer, ps, 100.0, 8.5)

# --- Scale With Brush Size ----------------------------------------------------------------------------------------
# On, a layer's size is its share of the brush's: half again as wide on a 10 pixel brush paints to 7.5 pixels out.
layer, ps = fresh([dict(WIDE, layerScale=1.5)], width_px=10.0)
stroke(ps)
assert close(pixel(layer, ps, 100.0, 6.5)[3], 0.8, Q), pixel(layer, ps, 100.0, 6.5)
assert pixel(layer, ps, 100.0, 8.5)[3] == 0.0, pixel(layer, ps, 100.0, 8.5)
# And on a 20 pixel brush to 15.
layer, ps = fresh([dict(WIDE, layerScale=1.5)], width_px=20.0)
stroke(ps)
assert close(pixel(layer, ps, 100.0, 13.5)[3], 0.8, Q), pixel(layer, ps, 100.0, 13.5)
# A layer may be many times the brush's size: 6 times a 4 pixel brush paints to 12 pixels out.
layer, ps = fresh([dict(WIDE, layerScale=6.0)], width_px=4.0)
stroke(ps)
assert close(pixel(layer, ps, 100.0, 10.5)[3], 0.8, Q), pixel(layer, ps, 100.0, 10.5)
assert pixel(layer, ps, 100.0, 13.5)[3] == 0.0, pixel(layer, ps, 100.0, 13.5)
# Off, its own 30 pixels whatever the brush's size.
layer, ps = fresh([dict(WIDE, layerScale=1.5, layerSizeScales=False)], width_px=10.0)
stroke(ps)
assert close(pixel(layer, ps, 100.0, 13.5)[3], 0.8, Q), pixel(layer, ps, 100.0, 13.5)
assert pixel(layer, ps, 100.0, 16.5)[3] == 0.0, pixel(layer, ps, 100.0, 16.5)

# --- Affects and Colour From -----------------------------------------------------------------------------------------
# Colour only, from the sub colour (blue), Normal: the shape stays the line's, its middle turns blue.
layer, ps = fresh([tip(ps, 6.0, dualMode=NORMAL, layerAffects=2, layerColorFrom=1)])
stroke(ps)
r, g, bl, a = pixel(layer, ps, 100.0, 0.5)
assert close(a, 0.8, Q) and bl > r, (r, g, bl, a)
r, g, bl, a = pixel(layer, ps, 100.0, 8.5)
assert close(a, 0.8, Q) and r > bl, "the colour changes only where it lays"
# Both: a paint of its own, laid on the line's as a layer is on a layer (W3C's source-over with the mode's blend), each
# at the line's opacity already: together they cover more than it.
CB, CS = (0.7, 0.5, 0.3), (0.2, 0.6, 0.9)
BLENDS = {NORMAL: lambda b, s: s, SUBTRACT: lambda b, s: b - s, 10: lambda b, s: b + s - 1.0,  # (Linear Burn)
          12: lambda b, s: 1.0 - 2.0 * (1.0 - b) * s, 11: lambda b, s: 1.0 if b + s >= 1.0 else 0.0}  # (Height, Hard Mix)
BARE = {NORMAL: lambda s: s, SUBTRACT: lambda s: 1.0 - s, 10: lambda s: s, 12: lambda s: 1.0}
for mode, blend in BLENDS.items():
    layer, ps = fresh([tip(ps, 6.0, dualMode=mode, layerAffects=1, layerColorFrom=1)])
    wm.set_draw(line_color=(*CB, 0.8), sub_color=(*CS, 1.0))
    tool("flow", 0.5)
    tool("rendering", 1)
    stroke(ps)
    got = pixel(layer, ps, 100.0, 0.5)
    ab, own = 0.8 * 0.5, 0.8
    if mode == 11:  # (it lays nothing where nothing lies below: the line's own coverage)
        want_a, co = ab, [ab * (b + (blend(b, s) - b) * own) for b, s in zip(CB, CS)]
    else:
        want_a = own + ab - own * ab
        co = [BARE[mode](s) * own * (1.0 - ab) + b * ab * (1.0 - own) + own * ab * blend(b, s) for b, s in zip(CB, CS)]
    assert close(got[3], want_a, 2 * Q), (mode, got, want_a)
    assert all(close(g / got[3], min(1.0, max(0.0, c / want_a)), 0.02) for g, c in zip(got, co)), \
        (mode, [g / got[3] for g in got[:3]], [c / want_a for c in co])
# Shape only: the line's colour stays red where the blue layer lays.
layer, ps = fresh([tip(ps, 6.0, dualMode=NORMAL, layerAffects=0, layerColorFrom=1)])
stroke(ps)
r, g, bl, a = pixel(layer, ps, 100.0, 0.5)
assert r > bl, (r, g, bl, a)
# Colour only leaves the shape: a Subtract that changes only the colour cuts nothing out.
layer, ps = fresh([tip(ps, 6.0, dualMode=SUBTRACT, layerAffects=2)])
stroke(ps)
assert close(pixel(layer, ps, 100.0, 0.5)[3], 0.8, Q), pixel(layer, ps, 100.0, 0.5)
# Shape and colour together: a mode that changes white (Multiply 1, Subtract 3, Darken 4) lays a wider layer past the
# line, one that leaves white as it is (Add 2, Screen 6) nothing there.
for mode, past in ((MULTIPLY, True), (SUBTRACT, True), (4, True), (2, False), (6, False)):
    layer, ps = fresh([tip(ps, 30.0, dualMode=mode, layerAffects=1, layerColorFrom=1)])
    stroke(ps)
    a = pixel(layer, ps, 100.0, 13.5)[3]
    assert (a > 0.7) if past else (a == 0.0), ("a wider layer's paint past the line", mode, a)

# --- At most three above the base; saved as a list and opened again ---------------------------------------------
layer, ps = fresh([WIDE, CUT, tip(ps, 4.0), tip(ps, 5.0)])
root = tempfile.mkdtemp(prefix="oanim_layers_")
layer = oanim.data.layers.active
ops.layer.new()
vector = oanim.data.layers.active
vector.add_curve([(-0.5, 0.0), (0.0, 0.2), (0.5, 0.0)])
vector.select_points([0, 1, 2])
path = os.path.join(root, "layers.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
with zipfile.ZipFile(path) as archive:
    entries = {n: archive.read(n) for n in archive.namelist()}
doc = json.loads(entries["document.json"])
shape = [l for l in doc["document"]["layers"] if l.get("name") == vector.name][0]["drawing"]["shapes"][0]
shape["style"]["brush"] = {"name": "Round (built-in)", "engine": 2,
                           "dual": [WIDE, dict(CUT, layerScale=0.25, layerSizeScales=False), tip(ps, 4.0),
                                    tip(ps, 5.0)]}
# And one saved with a dual tip before Brush Layers: its mode and Combine Colour the brush's.
doc["document"]["layers"].append(json.loads(json.dumps(
    [l for l in doc["document"]["layers"] if l.get("name") == vector.name][0])))
old = doc["document"]["layers"][-1]
old["name"] = "Old"
old["id"] = max(l["id"] for l in doc["document"]["layers"]) + 1
old["drawing"]["shapes"][0]["style"]["brush"] = {"name": "Round (built-in)", "engine": 2, "dualMode": SUBTRACT,
                                                  "dualColors": True, "dual": {"name": "Round (built-in)",
                                                                               "drawSize": 0.01}}
# And one layer, Normal, changing the shape only (Affects at its default): saved again it stays Normal.
doc["document"]["layers"].append(json.loads(json.dumps(old)))
one = doc["document"]["layers"][-1]
one["name"] = "One"
one["id"] = old["id"] + 1
one["drawing"]["shapes"][0]["style"]["brush"] = {"name": "Round (built-in)", "engine": 2,
                                                  "dual": dict(WIDE, layerAffects=0)}
entries["document.json"] = json.dumps(doc).encode("utf-8")
with zipfile.ZipFile(path, "w") as archive:
    for n, data in entries.items():
        archive.writestr(n, data)
assert ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
by_name = {l.name: l for l in oanim.data.layers}
got = by_name[vector.name].shape_brush(0)["dual"]
assert isinstance(got, list) and len(got) == 3, got
assert got[0]["dualMode"] == NORMAL and got[1]["dualMode"] == SUBTRACT, [g["dualMode"] for g in got]
assert close(got[0]["drawSize"], 30.0 * ps, 1e-6)
assert close(got[1]["layerScale"], 0.25, 1e-6) and got[1]["layerSizeScales"] is False, got[1]
olds = by_name["Old"].shape_brush(0)["dual"]
assert isinstance(olds, dict) and olds["dualMode"] == SUBTRACT and olds["layerAffects"] == 1, olds
# Saved again, three layers stay three, one stays one.
path2 = os.path.join(root, "again.oanim")
assert ops.wm.save_as_mainfile(filepath=path2) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=path2) == {"FINISHED"}
by_name = {l.name: l for l in oanim.data.layers}
assert len(by_name[vector.name].shape_brush(0)["dual"]) == 3
again = by_name[vector.name].shape_brush(0)["dual"][1]
assert close(again["layerScale"], 0.25, 1e-6) and again["layerSizeScales"] is False, again
assert by_name["Old"].shape_brush(0)["dual"]["layerAffects"] == 1
assert by_name["One"].shape_brush(0)["dual"]["dualMode"] == NORMAL, by_name["One"].shape_brush(0)["dual"]["dualMode"]

# --- Taper and Fade Out are the whole stroke's: every layer thins and fades with the base ----------------------------
# A layer as the + button adds it (the tip, half its size, its own settings plain), under the Tapered pen whose ends
# thin by widths, then with Fade Out alone: at each place along the line a layer's stamp is the share of its middle
# size the base's is there (a layer half as wide thins over the same stretch, not half of it).


def ends_follow(**base):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Tapered")
    lps = oanim.data.layers.active.raster_info["pixel_size"]
    wm.set_draw(line_width=20.0 * lps, line_color=RED)
    tool("stabilizeWindow", 0)
    tool("dual", json.dumps({"name": "Round (built-in)", "layerScale": 0.5, "spacing": 0.5}))
    for k, v in base.items():
        tool(k, v if not isinstance(v, float) or k != "fadeLength" else v * lps)
    rows = ";".join("%r,%r,1.0,%r" % (x * lps, 0.0, 0.01 * i) for i, x in enumerate(range(0, 400, 4)))
    assert ops.draw.stroke(samples=rows, pixel=lps, live="0") == {"FINISHED"}
    base_stamps, _ = _oanim.raster_traced_stamps()
    layer_stamps = _oanim.raster_traced_dual_stamps()
    b_mid = max(s[2] for s in base_stamps)
    l_mid = max(s[2] for s in layer_stamps)
    worst = 0.0
    floor = min(s[2] for s in layer_stamps)
    for s in layer_stamps:
        near = min(base_stamps, key=lambda b: abs(b[0] - s[0]))
        # Both thin to the same pixel-wide floor, a bigger share of a narrower layer: compared above it.
        if s[2] > floor * 1.2:
            worst = max(worst, abs(s[2] / l_mid - near[2] / b_mid))
    first = layer_stamps[0][2] / l_mid
    return first, worst


first, worst = ends_follow()
assert first < 0.3 and worst < 0.1, ("a layer tapers as the base does", first, worst)
# The Tapered pen's tapers are held to the pen's first few samples (Taper By Speed): here 32 pixels, shorter than its
# 60 pixel start taper and than the 30 a layer half as wide would get from its own widths, so both were cut alike.
# Off, the start's full length shows: the half-size layer still thins over the base's 60 pixels, not 30.
first, worst = ends_follow(taperBySpeed=0)
assert first < 0.3 and worst < 0.1, ("a layer tapers over the base's whole start taper", first, worst)
first, worst = ends_follow(taperOn=0, fadeOn=1, fadeLength=150.0)
last = _oanim.raster_traced_dual_stamps()
assert last[-1][2] < 0.5 * max(s[2] for s in last) and worst < 0.1, ("a layer fades out as the base does", worst)
# --- The base's grain is the base's own: a layer above with none lays solid where it alone lays ------------------------
GRAIN = {"grain": 1, "grainName": "Charcoal", "grainScale": 0.1, "grainDepth": 1.0, "grainOffset": 0, "grainMode": 1,
         "grainEachStamp": 0, "grainPlace": 0}


def grained(layers):
    layer, ps = fresh(layers)
    for k, v in GRAIN.items():
        tool(k, v)
    stroke(ps)
    return layer, ps


layer, ps = grained([tip(ps, 40.0, dualMode=NORMAL)])
ring = [pixel(layer, ps, x, 15.0)[3] for x in range(20, 180, 2)]
assert min(ring) > 0.8 - Q and max(ring) < 0.8 + Q, ("the base's grain stays off the layer above", min(ring), max(ring))
# Under a Multiply layer laying fully, the base shows as it is: with its grain.
layer, ps = grained([tip(ps, 40.0, dualMode=MULTIPLY)])
middle = [pixel(layer, ps, x, 0.5)[3] for x in range(20, 180, 2)]
assert min(middle) < 0.5, ("the base keeps its grain", min(middle))
# A layer that lays nothing over it (Opacity 0) leaves the base as it is alone, grain and all.
layer, ps = grained(None)
alone = [pixel(layer, ps, x, y)[3] for x in range(20, 180, 3) for y in (0.5, 4.5, 8.5)]
layer, ps = grained([tip(ps, 40.0, dualMode=NORMAL, layerOpacity=0.0)])
under = [pixel(layer, ps, x, y)[3] for x in range(20, 180, 3) for y in (0.5, 4.5, 8.5)]
assert max(abs(a - b) for a, b in zip(alone, under)) <= Q, "a layer of no opacity changes nothing"

print("brush layers: ok")
