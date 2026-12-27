"""A brush's Drawing settings (BrushSettings' draw_*): how the Stroke Pen makes a line is the brush's, so a brush picked
is a pen, and the Draw tool's stabilization, pressure, taper, size and opacity edit the brush (each brush keeps its own
size, opacity and stabilization). Raster Layers' settings kept, older files' stabilizers and
tapers read as about the same, and the pens that come with the app (data/brushes/Brushes/Pens), each on the Round tip.

The Brush window's sections need the window: checked live on a private copy.

Run with:  OpenAnimate --background --python tests/test_brush_drawing.py
"""

import json
import math
import os
import tempfile
import zipfile

import oanim

wm = oanim.wm
ops = oanim.ops


def close(a, b, tolerance=1e-4):
    return abs(a - b) < tolerance


def fresh():
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new()
    doc = oanim.data.document
    doc.frame_current = 0
    ops.draw.preset_load(name="Ink")
    return oanim.data.layers.active, 2.0 / doc.height


def stroke_text(path, pressure, count=80, seconds=0.5, tilt=None):
    rows = []
    for i in range(count):
        u = i / (count - 1)
        x, y = path(u)
        row = "%f,%f,%f,%f" % (x, y, pressure(u), u * seconds)
        if tilt:
            row += ",%f,%f" % tilt(u)
        rows.append(row)
    return ";".join(rows)


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, setting


# --- The pens that come with the app are brushes, each on the Round tip --------------------------------------------
fresh()
pens = {p["name"]: p for p in wm.draw_presets()}
for name in ("Ink", "Pencil", "Marker", "Tapered", "Mouse"):
    assert pens[name]["category"] == "Pens" and pens[name]["mode"] == "FREEHAND", pens[name]
brushes = {p["name"]: p for p in oanim.assets.brush_presets(True)}
assert brushes["Tapered"]["group"] == "Pens" and brushes["Tapered"]["builtin"]
for name in ("Ink", "Pencil", "Marker", "Tapered", "Mouse"):
    assert brushes[name]["shape"] == "Round (built-in)" and close(brushes[name]["brush"]["spacing"], 0.02), brushes[name]
assert close(pens["Tapered"]["taper_end"], 0.3) and close(pens["Tapered"]["taper_start"], 0.15)
assert not any(p["taper_time"] for p in pens.values()), "no pen tapers by time: those that did taper by speed"
assert pens["Ink"]["min_size"] == 0.0 and pens["Tapered"]["min_size"] == 0.0, "they come to a point"
assert not pens["Marker"]["use_pressure"] and close(pens["Mouse"]["speed_width"], 0.8)
ops.draw.preset_load(name="Marker")
s = wm.draw_settings()
assert tuple(s["fill_color"]) == (1.0, 1.0, 1.0, 1.0), "new shapes are filled white until a colour is picked"
assert s["preset"] == "Marker" and not s["use_pressure"] and close(s["stabilization"], 0.28)
assert close(s["line_width"], 0.02), "a pen's brush sets the width it draws at"

# --- The Draw tool's settings are the brush's ----------------------------------------------------------------------
layer, pixel = fresh()
tool("drawStabilizationAmount", 0.44)
tool("drawStartTaper", 0.1)
s = wm.draw_settings()
assert close(s["stabilization"], 0.44) and close(s["taper_start"], 0.1), "read from the brush"
wm.set_draw(stabilization=0.3, taper_end=0.5)
ops.draw.stroke(samples=stroke_text(lambda u: (-0.5 + u, 0.1), lambda u: 0.6), pixel=pixel)
b = layer.shape_brush(layer.shape_count - 1)
assert close(b["drawStabilizationAmount"], 0.3) and close(b["drawEndTaper"], 0.5), "the header's edits went into the brush"
assert not b["drawTaperTime"]
# The brush's size set on its own: the tool draws at it.
tool("drawSize", 0.033)
ops.draw.stroke(samples=stroke_text(lambda u: (-0.5 + u, 0.1), lambda u: 0.6), pixel=pixel)
assert close(layer.shape_style(layer.shape_count - 1)["line_width"], 0.033), layer.shape_style(layer.shape_count - 1)
assert close(wm.draw_settings()["line_width"], 0.033), wm.draw_settings()["line_width"]
# Fidelity stays with the tool: a brush picked doesn't change it.
wm.set_draw(fidelity=0.9)
ops.draw.preset_load(name="Tapered")
assert close(wm.draw_settings()["fidelity"], 0.9)

# --- Size, opacity and stabilization are each brush's ---------------------------------------------------------------
layer, pixel = fresh()
ink = wm.draw_settings()
ops.draw.preset_load(name="Marker")
wm.set_draw(line_width=0.05, line_color=(0.0, 0.0, 0.0, 0.6), stabilization=0.5)
ops.draw.stroke(samples=stroke_text(lambda u: (-0.5 + u, 0.1), lambda u: 0.6), pixel=pixel)
b = layer.shape_brush(layer.shape_count - 1)
assert close(b["drawSize"], 0.05) and close(b["drawOpacity"], 0.6) and close(b["drawStabilizationAmount"], 0.5), b
assert close(layer.shape_style(layer.shape_count - 1)["line"][3], 0.6)
ops.draw.preset_load(name="Ink")
s = wm.draw_settings()
assert close(s["line_width"], ink["line_width"]) and close(s["line_color"][3], ink["line_color"][3]), "Ink brings its own"
assert close(s["stabilization"], ink["stabilization"]) and not close(ink["stabilization"], 0.5)
ops.draw.preset_load(name="Marker")
s = wm.draw_settings()
assert close(s["line_width"], 0.05) and close(s["line_color"][3], 0.6) and close(s["stabilization"], 0.5), \
    "Marker as it was changed to"
# A library brush keeps them too: saved with it.
library = tempfile.mkdtemp(prefix="oanim_brush_drawing_lib_")
ops.preferences.asset_library_set(directory=library)
assert ops.brush.preset_add(name="Thick", library="1", category="Mine", target="TOOL") == {"FINISHED"}
thick = {p["name"]: p for p in oanim.assets.brush_presets(True)}["Thick"]["brush"]
assert close(thick["drawSize"], 0.05) and close(thick["drawOpacity"], 0.6) and close(thick["drawStabilizationAmount"], 0.5)
ops.draw.preset_load(name="Ink")
assert ops.brush.preset_load(preset="Thick", library="1", target="TOOL") == {"FINISHED"}
s = wm.draw_settings()
assert close(s["line_width"], 0.05) and close(s["line_color"][3], 0.6) and close(s["stabilization"], 0.5), s
ops.preferences.asset_library_set(directory=tempfile.mkdtemp(prefix="oanim_brush_drawing_empty_"))

def samples(pressure, count=200):
    return [(100.0 + 400.0 * i / (count - 1), 100.0, pressure, 0.0, 0.0, i * 0.004) for i in range(count)]


def width_at(line, x):
    """The line's width at x (its points' radii, straight between them)."""
    points = line["points"]
    for a, b in zip(points, points[1:]):
        if a[0] <= x <= b[0]:
            u = (x - a[0]) / max(b[0] - a[0], 1e-9)
            return a[2] + (b[2] - a[2]) * u
    return points[-1][2]


common = dict(line_width=10.0, stabilization=0.0, use_pressure=False)

# --- Speed both ways: above 0 a fast pen thins the line, below 0 a slow one ------------------------------------------
def moving(seconds, count=100):
    return [(100.0 + 400.0 * i / (count - 1), 100.0, 0.9, 0.0, 0.0, i * seconds / (count - 1)) for i in range(count)]


steady = dict(common, min_size=0.2)
slow, fast = moving(4.0), moving(0.1)
assert width_at(wm.ink_stroke(slow, speed_width=-1.0, **steady), 300.0) < 0.3, "slow, -100%: thin"
assert width_at(wm.ink_stroke(fast, speed_width=-1.0, **steady), 300.0) > 0.95, "fast, -100%: full"
assert width_at(wm.ink_stroke(slow, speed_width=1.0, **steady), 300.0) > 0.95, "slow, 100%: full"
assert width_at(wm.ink_stroke(fast, speed_width=1.0, **steady), 300.0) < 0.3, "fast, 100%: thin"
faded = wm.ink_stroke(slow, speed_opacity=-1.0, **steady)["opacity"][10:-10]
assert max(faded) < 0.05, faded
wm.set_draw(speed_width=-0.5, speed_opacity=-2.0)
s = wm.draw_settings()
assert close(s["speed_width"], -0.5) and close(s["speed_opacity"], -1.0), "kept between -100% and 100%"
wm.set_draw(speed_width=0.0, speed_opacity=0.0)

# --- Follow Pen Direction: each point keeps the pen's lean, and the brush's stamps turn by it ----------------------
# Leaning straight up (tilt across 0, up 30 degrees): a quarter turn.
lean = [(100.0 + 2.0 * i, 100.0, 0.8, 0.0, 30.0, i * 0.004) for i in range(100)]
line = wm.ink_stroke(lean, follow_pen=True, pen_amount=1.0, pen_offset=0.0, stabilization=0.0)
assert all(close(t, math.pi / 2, 1e-3) for t in line["turn"]), line["turn"][:4]
line = wm.ink_stroke(lean, follow_pen=True, pen_amount=0.5, pen_offset=90.0, stabilization=0.0)
assert close(line["turn"][0], math.pi / 4 + math.pi / 2, 1e-3), "half of it, and a quarter turn more"
assert all(t == 0.0 for t in wm.ink_stroke(lean, stabilization=0.0)["turn"]), "off: no turn"
# A pen that never leans (a mouse): nothing to follow, so no turn, its offset neither.
flat = [(100.0 + 2.0 * i, 100.0, 0.8, 0.0, 0.0, i * 0.004) for i in range(100)]
assert all(t == 0.0 for t in wm.ink_stroke(flat, follow_pen=True, pen_amount=1.0, pen_offset=90.0,
                                            stabilization=0.0)["turn"]), "no lean: no turn"

# --- The settings saved: Drawing, Grain and Raster Layers ------------------------------------------------------------
layer, pixel = fresh()
for setting, value in (("drawStartTaper", 0.2), ("drawEndTaper", 0.1), ("drawEndOpacityTaper", 0.25), ("drawSpeedSize", -0.5),
                       ("rendering", 3), ("flow", 0.4), ("drawStabilizationAmount", 0.6), ("drawNibAngle", 45),
                       ("grain", 1), ("grainName", "Charcoal"), ("grainContrast", -0.5), ("grainInvert", 1),
                       ("grainFollowSize", 1),
                       ("rasterMode", 1), ("rasterWetness", 0.75), ("rasterAllLayers", 1)):
    tool(setting, value)
ops.draw.stroke(samples=stroke_text(lambda u: (-0.5 + u, 0.1), lambda u: 0.8), pixel=pixel)
before = layer.shape_brush(0)
path = os.path.join(tempfile.mkdtemp(prefix="oanim_brush_drawing_"), "saved.oanim")
ops.wm.save_as_mainfile(filepath=path)
ops.wm.open_mainfile(filepath=path)
after = oanim.data.layers.active.shape_brush(0)
assert after == before, {k: (before[k], after.get(k)) for k in before if before[k] != after.get(k)}
assert close(after["drawStartTaper"], 0.2) and after["rasterMode"] == 1 and after["grainName"] == "Charcoal"
assert after["grainFollowSize"]
assert close(after["drawEndOpacityTaper"], 0.25) and close(after["drawSpeedSize"], -0.5)
assert after["rendering"] == 3 and close(after["flow"], 0.4), (after["rendering"], after["flow"])
assert close(after["drawStabilizationAmount"], 0.6)


def rewritten(source, target, edit):
    """`source` saved again as `target` with its document's text changed by `edit`."""
    with zipfile.ZipFile(source) as z:
        entries = {name: z.read(name) for name in z.namelist()}
    entries["document.json"] = edit(entries["document.json"].decode("utf-8")).encode("utf-8")
    with zipfile.ZipFile(target, "w") as z:
        for name, data in entries.items():
            z.writestr(name, data)


# A file from before Stabilization was one amount: the stabilizer it had (Smart, with its Smoothing) at about its lag,
# and the pen's tapers, shares of 40 line widths, as long.
old = path.replace("saved.oanim", "old_drawing.oanim")


def to_old(text):
    def walk(node):
        if isinstance(node, dict):
            if "drawStabilizationAmount" in node:
                for key in ("drawStabilizationAmount", "drawStartTaper", "drawEndTaper"):
                    node.pop(key, None)
                node.update(drawSmoothing=0.6, drawTaperStart=0.3, drawTaperEnd=0.2)
            for value in node.values():
                walk(value)
        elif isinstance(node, list):
            for value in node:
                walk(value)

    data = json.loads(text)
    walk(data)
    return json.dumps(data)


rewritten(path, old, to_old)
ops.wm.open_mainfile(filepath=old)
b = oanim.data.layers.active.shape_brush(0)
lag = 2.0 / (2.0 * math.pi * 12.0 * (1.0 / 6.0) ** 0.6)
assert close(b["drawStabilizationAmount"], math.sqrt(lag), 1e-3), (b["drawStabilizationAmount"], math.sqrt(lag))
assert close(b["drawStartTaper"], 0.3 * 40 / 20, 1e-3) and close(b["drawEndTaper"], 0.2 * 40 / 20, 1e-3), b

# A solid line drawn before every brush had a tip stays solid.
layer, pixel = fresh()
layer.add_curve([(-0.5, -0.3), (0.5, -0.3)])
assert ops.mesh.select_all() == {"FINISHED"} and ops.mesh.brush_set(brush="") == {"FINISHED"}
assert layer.shape_brush(0)["name"] == ""
ops.wm.save_as_mainfile(filepath=path)
ops.wm.open_mainfile(filepath=path)
assert oanim.data.layers.active.shape_brush(0)["name"] == "", "a solid line in a file stays solid"
# Its Drawing settings are saved with it.
assert ops.mesh.select_all() == {"FINISHED"}
assert ops.brush.setting_set(setting="drawEndTaper", value="0.35") == {"FINISHED"}
ops.wm.save_as_mainfile(filepath=path)
ops.wm.open_mainfile(filepath=path)
b = oanim.data.layers.active.shape_brush(0)
assert b["name"] == "" and close(b["drawEndTaper"], 0.35), b
# Kept as a brush and picked as a pen, it draws with the Round tip: every line brush has one.
ops.preferences.asset_library_set(directory=tempfile.mkdtemp(prefix="oanim_brush_drawing_plain_"))
assert ops.mesh.select_all() == {"FINISHED"}
assert ops.brush.preset_add(name="Plain", library="1", category="Mine") == {"FINISHED"}
assert ops.brush.preset_load(preset="Plain", library="1", target="TOOL") == {"FINISHED"}
layer = oanim.data.layers.active
ops.draw.stroke(samples=stroke_text(lambda u: (-0.5 + u, 0.2), lambda u: 0.8), pixel=pixel)
assert layer.shape_brush(layer.shape_count - 1)["name"] == "Round (built-in)", layer.shape_brush(layer.shape_count - 1)
ops.preferences.asset_library_set(directory=tempfile.mkdtemp(prefix="oanim_brush_drawing_empty_"))

# Out of range from a file or script: kept in range.
layer, pixel = fresh()
tool("rasterMode", 9)
tool("drawStartTaper", 7)
tool("drawStabilizationAmount", -3)
tool("rendering", 9)
tool("flow", 2)
ops.draw.stroke(samples=stroke_text(lambda u: (-0.5 + u, 0.1), lambda u: 0.8), pixel=pixel)
ops.wm.save_as_mainfile(filepath=path)
ops.wm.open_mainfile(filepath=path)
b = oanim.data.layers.active.shape_brush(0)
assert b["rasterMode"] == 3 and b["drawStartTaper"] == 1.0 and b["drawStabilizationAmount"] == 0.0, b
assert b["rendering"] == 5 and b["flow"] == 1.0, (b["rendering"], b["flow"])

print("brush drawing: all passed")
