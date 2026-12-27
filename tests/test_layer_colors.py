"""Layer Color (each brush layer's own colour, which took the Sub Colour's place): with it on, a layer's stamps take its
colour laid on the drawing colour by its Color Blend and mixed in by its Strength (0 the drawing colour). A line keeps
its own in its brush; the Draw tool's header Brush Options sets the next lines' and Reset takes them back to the brush
preset's, without marking the pen changed. Older brushes' Sub Color Mix and Color From Sub open as Layer Color toward
the line's sub colour. Shape Along Stroke's Angle Drift and Size Wave wander smoothly along the line without drawing
random numbers.

Run with:  OpenAnimate --background --python tests/test_layer_colors.py
"""

import colorsys
import json
import math
import os
import tempfile

import oanim

wm, ops = oanim.wm, oanim.ops
_oanim = oanim._oanim
ALONG = [(-200.0 + 5.0 * i, 0.0) for i in range(81)]
root = tempfile.mkdtemp(prefix="oanim_layer_colors_")


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def fresh(raster=True):
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    if raster:
        assert ops.layer.new_raster() == {"FINISHED"}
    else:
        assert ops.layer.new() == {"FINISHED"}
    return oanim.data.layers.active, 2.0 / doc.height


PLAIN = {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "antiAliasPx": 0.0, "flow": 1.0, "rendering": 0,
         "mergedAlpha": 0, "grain": 0, "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0, "stabilizeWindow": 0,
         "rasterMode": 0, "dual": "", "subColor": 0.0, "colorDynamics": 0, "layerColorOn": 0}


def line(ps, color, points=ALONG, **extra):
    ops.draw.preset_load(name="Ink")
    wm.set_draw(line_width=20.0 * ps, line_color=color)
    settings = dict(PLAIN)
    settings.update(extra)
    for k, v in settings.items():
        tool(k, v)
    rows = ["%r,%r,1.0,%r" % (x * ps, y * ps, 0.012 * i) for i, (x, y) in enumerate(points)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps, live="0") == {"FINISHED"}


def straight(p):
    return [c / p[3] for c in p[:3]] if p[3] > 0 else [0.0, 0.0, 0.0]


def middle(layer, ps):
    return [straight(layer.raster_pixel((x + 0.5) * ps, 0.5 * ps)) for x in range(-150, 150, 10)]


def near(a, b, tol=0.012):
    return max(abs(x - y) for x, y in zip(a, b)) < tol


def colored(drawing, layer_color, strength=1.0, blend=0, **extra):
    layer, ps = fresh()
    r, g, b = layer_color
    line(ps, tuple(drawing) + (1.0,), layerColorOn=1, layerColorR=r, layerColorG=g, layerColorB=b,
         layerColorStrength=strength, layerColorBlend=blend, **extra)
    return middle(layer, ps)


def every(pixels, want, tol=0.012):
    assert all(near(p, want, tol) for p in pixels), (pixels[0], want)


# --- Which of a stamp's two colours a shift moves -----------------------------------------------------------------------
STEADY = '{"value": {"random": {"min": -1.0, "max": -1.0}}}'
for target, want in ((0, (0.3, 0.15, 0.3)), (1, (0.4, 0.2, 0.3)), (2, (0.3, 0.15, 0.3)), (3, (0.3, 0.15, 0.4))):
    every(colored((0.8, 0.4, 0.0), (0.0, 0.0, 0.8), 0.5, colorDynamics=1, valDrift=0.2, colorTarget=target,
                  dynamics=STEADY), want)
# Two colours change by one amount, the largest either has room for: up by all of the darker one's 0.6, the brighter one
# held at white; a colour alone only by its own room.
for target, want in ((0, (1.0, 0.5, 0.5)), (3, (0.7, 0.2, 0.2))):
    every(colored((0.8, 0.0, 0.0), (0.4, 0.4, 0.4), 0.5, colorDynamics=1, valDrift=0.9, colorTarget=target,
                  dynamics='{"value": {"random": {"min": 1.0, "max": 1.0}}}'), want)
half = colored((0.8, 0.0, 0.0), (0.4, 0.4, 0.4), 0.0, colorDynamics=1, valDrift=0.9, colorTarget=0, spacing=1.2,
               dynamics='{"value": {"random": {"min": 0.0, "max": 1.0}}}')
half = [p[0] for p in half if p[0] > 0.0]
assert 0.35 < sum(v > 0.999 for v in half) / len(half) < 0.95, ("two thirds of the way is past white", half)


# --- The blends, worked out here -----------------------------------------------------------------------------------------
D, L = (0.8, 0.3, 0.2), (0.2, 0.5, 0.9)
every(colored(D, L, blend=0), L)
every(colored(D, L, strength=0.5, blend=0), [(a + b) / 2 for a, b in zip(D, L)])
every(colored(D, L, strength=0.0, blend=0), D)
every(colored(D, L, blend=1), [a * b for a, b in zip(D, L)])
every(colored(D, L, blend=2), [1 - (1 - a) * (1 - b) for a, b in zip(D, L)])
every(colored(D, L, blend=3), [2 * a * b if a < 0.5 else 1 - 2 * (1 - a) * (1 - b) for a, b in zip(D, L)])
dh, ds, dv = colorsys.rgb_to_hsv(*D)
lh, ls, lv = colorsys.rgb_to_hsv(*L)
every(colored(D, L, blend=4), colorsys.hsv_to_rgb(lh, ds, dv))
every(colored(D, L, blend=5), colorsys.hsv_to_rgb(dh, ls, dv))
every(colored(D, L, blend=6), colorsys.hsv_to_rgb(lh, ls, dv))
# A grey has no hue: Hue of a white or grey layer colour, Saturation on a grey drawing colour stay grey, never red.
B, G = (0.1, 0.4, 0.9), (0.5, 0.5, 0.5)
every(colored(B, (1.0, 1.0, 1.0), blend=4), (0.9, 0.9, 0.9))
every(colored(B, G, blend=4), (0.9, 0.9, 0.9))
every(colored(G, L, blend=5), G)
every(colored(B, G, blend=6), (0.9, 0.9, 0.9))
# Half of a Multiply: the drawing colour half way to the product.
every(colored(D, L, strength=0.5, blend=1), [(a + a * b) / 2 for a, b in zip(D, L)])
# Off, the colour stays the drawing colour, whatever the layer colour is.
layer, ps = fresh()
line(ps, D + (1.0,), layerColorOn=0, layerColorR=0.0, layerColorG=1.0, layerColorB=0.0)
every(middle(layer, ps), D)

# --- A brush layer's own: the base's colour stays the drawing colour, the layer above takes its own --------------------
layer, ps = fresh()
over = {"name": "Round (built-in)", "layerScale": 1.0, "spacing": 0.1, "falloff": 0, "antiAliasPx": 0.0,
        "dualMode": 0, "layerAffects": 1, "layerColorOn": True, "layerColorR": 0.0, "layerColorG": 1.0,
        "layerColorB": 0.0, "layerColorStrength": 1.0}
line(ps, (1.0, 0.0, 0.0, 1.0), dual=json.dumps(over))
got = middle(layer, ps)
assert all(p[1] > 0.9 and p[0] < 0.1 for p in got), ("the layer above in its own colour", got[0])

# --- A line keeps its own; the header's Brush Options sets the next lines' and Reset takes them back ------------------
layer, ps = fresh(raster=False)
ops.draw.preset_reset(name="Ink")
ops.draw.preset_load(name="Ink")
wm.set_draw(line_width=20.0 * ps, line_color=(1.0, 0.0, 0.0, 1.0))


def header_items():
    def walk(items):
        for it in items:
            yield it
            yield from walk(it.get("children", []))
    h = json.loads(_oanim.draw_header())
    return {it["id"]: it for it in walk(h["left"] + h["right"])}


def apply(id, value):
    why = _oanim.draw_header_apply(id, json.dumps(value))
    assert not why, (id, why)


items = header_items()
assert "brush_options" not in items, "no Layer Color on: no Brush Options"
# A brush with Layer Color on (Brush Settings turns it on and sets Strength and Color Blend), saved as a preset.
for k, v in (("layerColorOn", 1), ("layerColorR", 0.0), ("layerColorG", 1.0), ("layerColorB", 0.0),
             ("layerColorStrength", 0.5), ("layerColorBlend", 1)):
    tool(k, v)
assert ops.brush.preset_add(name="Tinted", target="TOOL") == {"FINISHED"}
items = header_items()
assert "brush_options" in items and "layer_color0" in items, sorted(items)
assert not [k for k in items if k.startswith(("layer_color_on", "layer_color_strength", "layer_color_blend"))],     "only the colour can be changed there"
assert items["layer_colors_reset"].get("enabled") is False, "nothing to reset yet"
assert items["brush_options"].get("swatches") == [[0.0, 1.0, 0.0]], items["brush_options"]
apply("layer_color0", [0.0, 0.0, 1.0, 1.0])
items = header_items()
assert items.get("layer_colors_reset", {}).get("enabled", True), "a change to reset"
assert items["brush_options"].get("swatches") == [[0.0, 0.0, 1.0]], ("its colour on the button", items["brush_options"])


def draw_vector():
    rows = ["%r,%r,1.0,%r" % (x * ps, y * ps, 0.012 * i) for i, (x, y) in enumerate(ALONG)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps, live="0") == {"FINISHED"}
    return layer.shape_brush(layer.shape_count - 1)


first = draw_vector()
assert first["layerColorOn"] and first["layerColorB"] == 1.0 and abs(first["layerColorStrength"] - 0.5) < 1e-6, first
assert first["layerColorBlend"] == 1, first
apply("layer_colors_reset", True)
second = draw_vector()
assert second["layerColorOn"] and second["layerColorG"] == 1.0 and second["layerColorB"] == 0.0, ("Reset", second)
assert abs(second["layerColorStrength"] - 0.5) < 1e-6 and second["layerColorBlend"] == 1, "Reset: only the colour"
again = layer.shape_brush(0)
assert again["layerColorOn"] and again["layerColorB"] == 1.0, "the first line keeps its own"

# --- Saved: a line's own Layer Color, and an older Sub Color Mix opening as Layer Color toward the line's sub colour ---
path = os.path.join(root, "kept.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
layer = oanim.data.layers.active
kept = layer.shape_brush(0)
assert kept["layerColorOn"] and kept["layerColorB"] == 1.0 and kept["layerColorBlend"] == 1, kept

layer, ps = fresh(raster=False)
ops.draw.preset_load(name="Ink")
wm.set_draw(line_width=20.0 * ps, line_color=(1.0, 0.0, 0.0, 1.0), sub_color=(0.1, 0.8, 0.3, 1.0))
tool("layerColorOn", 0)
tool("subColor", 0.4)
rows = ["%r,%r,1.0,%r" % (x * ps, y * ps, 0.012 * i) for i, (x, y) in enumerate(ALONG)]
assert ops.draw.stroke(samples=";".join(rows), pixel=ps, live="0") == {"FINISHED"}
old = layer.shape_brush(0)
assert abs(old["subColor"] - 0.4) < 1e-6 and not old["layerColorOn"], old
path = os.path.join(root, "old.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
taken = oanim.data.layers.active.shape_brush(0)
assert taken["layerColorOn"] and abs(taken["layerColorStrength"] - 0.4) < 1e-6 and taken["subColor"] == 0.0, taken
assert near((taken["layerColorR"], taken["layerColorG"], taken["layerColorB"]), (0.1, 0.8, 0.3), 1e-5), taken
assert taken["layerColorBlend"] == 0, taken

# --- Angle Drift and Size Wave: smooth wanders along the line, no random numbers drawn ---------------------------------
STAMP = ("x", "y", "rx", "ry", "angle")


def stamps(**extra):
    layer, ps = fresh()
    settings = dict(name="Round (built-in)", shapeDynamics=1, align=0, jitter=0.0, roundness=0.5)
    settings.update(extra)
    line(ps, (0.0, 0.0, 0.0, 1.0), [(-300.0 + 5.0 * i, 0.0) for i in range(121)], **settings)
    got, _ = _oanim.raster_traced_stamps()
    return [dict(zip(STAMP, t)) for t in got]


plain = stamps()
drift = stamps(angleDrift=math.pi)
assert len(drift) == len(plain) and all(abs(a["x"] - b["x"]) < 1e-4 for a, b in zip(plain, drift)), "same places"
turns = [s["angle"] for s in drift]
assert max(turns) - min(turns) > 0.5, ("the turn wanders", min(turns), max(turns))
assert all(abs(a - b) < 0.2 for a, b in zip(turns, turns[1:])), "smoothly"
assert all(abs(s["angle"] - plain[0]["angle"]) <= 0.5 * math.pi + 1e-4 for s in drift), "within the drift"
off = stamps(angleDrift=math.pi, shapeDynamics=0)
assert all(abs(s["angle"] - plain[0]["angle"]) < 1e-5 for s in off), "Shape Along Stroke off: no drift"

wave = stamps(sizeVariationAmp=0.5, sizeVariationScale=0.05)
full = max(s["rx"] for s in plain)
sizes = [s["rx"] for s in wave]
assert min(sizes) >= 0.5 * full - 1e-4 and max(sizes) <= full + 1e-4, (min(sizes), max(sizes), full)
assert max(sizes) - min(sizes) > 0.15 * full, ("the width wanders", min(sizes), max(sizes))
assert all(abs(a - b) < 0.12 * full for a, b in zip(sizes, sizes[1:])), "smoothly"

print("layer colors: ok")
