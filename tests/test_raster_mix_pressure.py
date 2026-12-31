"""Raster Layers' Pressure and Sample All Layers (the brush plan's stage 7): a stamp that mixes takes up less of what is
under it where the pen pressed lightly, by Color Pickup's dynamics (BrushDynamic::Pickup, brush_own_paint; its Pressure
input is what the setting rasterPressure sets; a full press, and the mouse, take up as set), and with Sample All Layers a stroke on a raster layer takes its colours up from what every shown layer
shows (raster_layers_seen: rendered on the GPU, or without one, as here, the shown raster layers laid over each other),
not just its own. The Traced engine (the only one).

Run with:  OpenAnimate --background --python tests/test_raster_mix_pressure.py
"""

import json
import os
import tempfile

import oanim

wm, ops = oanim.wm, oanim.ops
ORANGE = (0.9, 0.6, 0.1, 1.0)
BLUE = (0.0, 0.2, 1.0, 1.0)
ALONG = [(-200.0 + 5.0 * i, 0.0) for i in range(81)]
DOWN = [(0.0, -150.0 + 5.0 * i) for i in range(61)]


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def line(ps, color, points, engine, pressure=1.0, **extra):
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    wm.set_draw(line_width=20.0 * ps, line_color=color)
    base = {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "flow": 1.0, "rendering": 0, "mergedAlpha": 0, "grain": 0,
            "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0, "drawPressure": 0, "drawOpacityPressure": 0,
            "stabilizeWindow": 0, "rasterMode": 0, "rasterStrength": 0.5, "rasterWetness": 0.3, "rasterPull": 0.7,
            "rasterPressure": 0.0, "rasterAllLayers": 0, "waterEdge": 0, "dual": ""}
    base.update(extra)
    after = base.pop("dynamics2", None)
    for k, v in base.items():
        tool(k, v)
    if after:
        tool("dynamics", after)
    rows = ["%r,%r,%r,%r" % (x * ps, y * ps, pressure, 0.012 * i) for i, (x, y) in enumerate(points)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}


def fresh():
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    return oanim.data.layers.active, 2.0 / doc.height


def picked(layer, ps):
    """The red the smudge carried down past the orange line (orange has red; the smudge's own blue none)."""
    return sum(layer.raster_pixel((0.5) * ps, (y + 0.5) * ps)[0] for y in range(15, 60, 3))


SMEAR = {"rasterMode": 1}

for engine in (1,):
    # --- Pressure: a light press takes up less, a full press as set; without Pressure it changes nothing -------------
    def smudge(pressure, **extra):
        layer, ps = fresh()
        line(ps, ORANGE, ALONG, engine)
        line(ps, BLUE, DOWN, engine, pressure, **dict(SMEAR, **extra))
        return picked(layer, ps)

    full = smudge(1.0)
    # Where the smudge carries little paint over the empty layer its own blue stands in for the rest (the reference's
    # Paint Amount rows on an empty layer), so a little under half of the red carried down shows.
    assert full > 0.45, (engine, full)
    assert smudge(1.0, rasterPressure=1.0) == full, "a full press takes up as set"
    assert smudge(0.2) == full, "without Pressure the press changes nothing"
    light = smudge(0.2, rasterPressure=1.0)
    half = smudge(0.2, rasterPressure=0.5)
    assert light < half < full and light < 0.5 * full, (engine, light, half, full)

    # The same through Color Pickup's own dynamics, as every setting's: Pressure, and any other input.
    def pickup(**inputs):
        return json.dumps({"pickup": inputs})

    said = smudge(0.2, dynamics2=pickup(pressure={"min": 0.5, "max": 1.0}))
    assert said == half, ("Pickup's Pressure from 50%", said, half)
    assert smudge(1.0, dynamics2=pickup(taper={"min": 0.0, "max": 0.0})) < 0.5 * full, "another input cuts it too"

    # --- Wet Paint's switch: off, a Smudge brush lays plain paint (its mode kept); setting a wet mode switched it on ---
    plain = smudge(1.0, rasterMode=0)
    assert smudge(1.0, wetPaint=0) == plain < 0.5 * full, (engine, plain, full)
    assert smudge(1.0) == full, "rasterMode set again: Wet Paint on"

    # --- Sample All Layers: colours from the layer under it too --------------------------------------------------------
    def on_top(all_layers, hide_below=False, **extra):
        layer, ps = fresh()
        line(ps, ORANGE, ALONG, engine)
        below = layer
        assert ops.layer.new_raster() == {"FINISHED"}
        top = oanim.data.layers.active
        if hide_below:
            below.visible = False
        line(ps, BLUE, DOWN, engine, **dict(SMEAR, rasterAllLayers=int(all_layers), **extra))
        return picked(top, ps), top, ps

    alone, top, ps = on_top(False)
    assert alone < 0.05, (engine, "its own layer has no orange", alone)
    seen, top, ps = on_top(True)
    assert seen > 0.45, (engine, "took up the orange below", seen)
    # Only what it laid is on its own layer: the orange line itself isn't copied up.
    assert top.raster_pixel((100.5) * ps, 0.5 * ps)[3] == 0.0
    hidden, top, ps = on_top(True, hide_below=True)
    assert hidden < 0.05, (engine, "a hidden layer isn't seen", hidden)
    # Past the document's frame, where the camera looks, and on the right of a layer of many pixels.
    for by, camera, resolution in ((2600, True, 100), (700, False, 400)):
        ps = fresh()[1]
        oanim.data.camera.location_x = by * ps if camera else 0.0
        line(ps, ORANGE, [(x + by, y) for x, y in ALONG], engine)
        assert ops.layer.new_raster() == {"FINISHED"}
        if resolution != 100:
            assert ops.raster.resolution_set(percent=str(resolution)) == {"FINISHED"}
        top = oanim.data.layers.active
        line(ps, BLUE, [(x + by, y) for x, y in DOWN], engine, **dict(SMEAR, rasterAllLayers=1))
        far = sum(top.raster_pixel((by + 0.5) * ps, (y + 0.5) * ps)[0] for y in range(15, 60, 3))
        assert abs(far - seen) < 0.2 * seen, (engine, by, resolution, far, seen)
    # A layer at half opacity gives less.
    layer, ps = fresh()
    line(ps, ORANGE, ALONG, engine)
    layer.opacity = 0.5
    assert ops.layer.new_raster() == {"FINISHED"}
    top = oanim.data.layers.active
    line(ps, BLUE, DOWN, engine, **dict(SMEAR, rasterAllLayers=1))
    assert 0.05 < picked(top, ps) < seen, (engine, picked(top, ps), seen)
    # Not mixing, it reads nothing.
    layer, ps = fresh()
    line(ps, ORANGE, ALONG, engine)
    assert ops.layer.new_raster() == {"FINISHED"}
    top = oanim.data.layers.active
    line(ps, BLUE, DOWN, engine, rasterAllLayers=1)
    assert picked(top, ps) < 0.05

# --- Saved: a new brush's pickup follows pressure from 40%; an older brush's rasterPressure reads into it; off stays off --
def as_saved(**extra):
    """The Draw tool's brush after setting `extra`, drawn with, saved and opened: its line's brush."""
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    for k, v in extra.items():
        tool(k, v)
    ps = 2.0 / oanim.data.document.height
    assert ops.draw.stroke(samples="%r,0,1,0;%r,0,1,0.1" % (-50 * ps, 50 * ps), pixel=ps) == {"FINISHED"}
    name = oanim.data.layers.active.name
    path = os.path.join(tempfile.mkdtemp(), "pickup.oanim")
    assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {"FINISHED"}
    return [l for l in oanim.data.layers if l.name == name][0].shape_brush(0)


new = as_saved(dual=json.dumps({"name": "Round (built-in)", "engine": 5}))["dual"]["dynamics"]["pickup"]
assert list(new) == ["pressure"] and abs(new["pressure"]["min"] - 0.4) < 1e-6 and new["pressure"]["max"] == 1.0, new
assert as_saved(rasterPressure=0)["dynamics"]["pickup"] == {}, "off is said, so it stays off"
assert as_saved(rasterPressure=0.25)["dynamics"]["pickup"]["pressure"]["min"] == 0.75
assert as_saved(rasterPressure=0.25, dynamics='{"size": {"tilt": {"min": 0.0, "max": 1.0}}}')["dynamics"]["pickup"]["pressure"]["min"] == 0.75, (
    "dynamics that don't say it, a script's from before it was one of them, leave it")

print("test_raster_mix_pressure: all passed")
