"""Raster layers (data/raster.hh, gpu/raster_paint.hh): a picture of pixels in tiles of no set size, painted with the
Draw tool's brush on the setup frame and erased with it; undo, save and open; Resolution and Match Camera.

Run with:  OpenAnimate --background --python tests/test_raster.py
"""

import os
import tempfile

import oanim

wm, ops = oanim.wm, oanim.ops
TILE = 256


def fresh():
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    # Wide enough to be solid in the middle: the Round tip's edges are soft, a few pixels' worth.
    tool("drawSize", 0.02)
    return oanim.data.layers.active, 2.0 / doc.height


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, setting


def samples(path, count=60, seconds=0.5, pressure=1.0):
    rows = []
    for i in range(count):
        u = i / (count - 1)
        x, y = path(u)
        rows.append("%f,%f,%f,%f" % (x, y, pressure, u * seconds))
    return ";".join(rows)


across = lambda u: (-0.5 + u, 0.1)
down = lambda u: (0.0, 0.4 - 0.6 * u)


def alpha(layer, x, y):
    return layer.raster_pixel(x, y)[3]


# --- A new raster layer: matched to the camera, empty ----------------------------------------------------------------
layer, pixel = fresh()
assert layer.type == "RASTER", layer.type
info = layer.raster_info
assert abs(info["resolution"] - 100.0) < 1e-3 and abs(info["camera_resolution"] - 100.0) < 1e-3, info
assert abs(info["pixel_size"] - pixel) < 1e-9, (info["pixel_size"], pixel)
assert layer.raster_tiles == [] and info["bytes"] == 0

# --- Painting: the line's pixels, in tiles only where it went ---------------------------------------------------------
assert ops.draw.stroke(samples=samples(across), pixel=pixel) == {"FINISHED"}
tiles = layer.raster_tiles
assert tiles, "painted tiles"
assert alpha(layer, 0.0, 0.1) > 0.95, alpha(layer, 0.0, 0.1)
assert alpha(layer, 0.0, 0.3) == 0.0 and alpha(layer, 0.0, -0.3) == 0.0, "nothing off the line"
# The tiles a line 1 unit long and a few pixels wide reaches at 540 pixels a unit: a row of them.
side = pixel * TILE
assert len(tiles) <= 4 * 2, len(tiles)
assert all(abs((t[1] + 0.5) * side - 0.1) < side for t in tiles), "only the tiles the line is in"
assert layer.raster_info["bytes"] == len(tiles) * TILE * TILE * 8
assert layer.raster_info["strokes"] == 1
# Premultiplied black (Ink).
r, g, b, a = layer.raster_pixel(0.0, 0.1)
assert r <= a + 1e-3 and r < 0.05, (r, g, b, a)

# --- Undo and redo ----------------------------------------------------------------------------------------------------
ops.ed.undo()
assert layer.raster_tiles == [], "undone"
ops.ed.redo()
assert [t[:2] for t in layer.raster_tiles] == [t[:2] for t in tiles] and alpha(layer, 0.0, 0.1) > 0.95, "redone"

# --- Copy on write: a stroke elsewhere leaves the first's tiles as they were (the same tiles) -------------------------
far = lambda u: (-0.5 + u, -0.6)
assert ops.draw.stroke(samples=samples(far), pixel=pixel) == {"FINISHED"}
after = {t[:2]: t[2] for t in layer.raster_tiles}
for t in tiles:
    assert after[t[:2]] == t[2], ("an untouched tile is shared, not made again", t)
assert len(after) > len(tiles)

# --- Painted as it is drawn is the same as painted at once --------------------------------------------------------------
wavy = lambda u: (-0.5 + u, 0.1 + 0.15 * __import__("math").sin(u * 9.0))
layer, pixel = fresh()
wm.set_draw(taper_start=0.4, taper_end=0.4)
ops.draw.stroke(samples=samples(wavy, count=90), pixel=pixel)
whole = layer
layer_live = None
ops.layer.new_raster()
layer_live = oanim.data.layers.active
assert ops.draw.stroke(samples=samples(wavy, count=90), pixel=pixel, live="1") == {"FINISHED"}
assert [t[:2] for t in whole.raster_tiles] == [t[:2] for t in layer_live.raster_tiles], "the same tiles"
worst = 0.0
for i in range(400):
    x = -0.55 + 1.1 * (i % 40) / 39.0
    y = -0.1 + 0.45 * (i // 40) / 9.0
    a = whole.raster_pixel(x, y)
    b = layer_live.raster_pixel(x, y)
    worst = max(worst, max(abs(p - q) for p, q in zip(a, b)))
assert worst < 2e-3, ("live painting matches painting the whole line", worst)
# Something was painted where the wave went, and tapered thin at its ends.
assert alpha(whole, *wavy(0.5)) > 0.9, alpha(whole, *wavy(0.5))


def live_matches(what, **settings):
    """The wave painted live and painted at once, with these brush settings: the same pixels."""
    got = []
    for live in ("0", "1"):
        layer, pixel = fresh()
        for k, v in settings.items():
            tool(k, v)
        wm.set_draw(taper_start=0.4, taper_end=0.4)
        assert ops.draw.stroke(samples=samples(wavy, count=90), pixel=pixel, live=live) == {"FINISHED"}
        got.append([layer.raster_pixel(-0.55 + 1.1 * (i % 80) / 79.0, -0.1 + 0.45 * (i // 80) / 19.0)
                    for i in range(1600)])
    worst = max(max(abs(p - q) for p, q in zip(a, b)) for a, b in zip(*got))
    assert worst < 2e-3, ("live painting matches painting the whole line", what, worst)
    assert max(p[3] for p in got[0]) > 0.2, what


# Each stamp shows at a low flow: the line's end painted over its settled stamps, every one of them.
live_matches("flow", flow=0.3, stabilizeWindow=0)
# Stabilized, the line as it lifts is fitted again, its settled stamps changed: settled again from the start.
live_matches("stabilized", flow=0.3, stabilizeWindow=36)
# Spaced a width apart, so a stamp left out would leave a hole (closely spaced, the others cover it).
live_matches("spaced", flow=0.3, spacing=1.0, stabilizeWindow=0)
tool("flow", 1.0)
tool("spacing", 0.02)

# --- Erase: as much taken away as the brush would lay down --------------------------------------------------------------
layer, pixel = fresh()
ops.draw.stroke(samples=samples(across), pixel=pixel)
before = alpha(layer, -0.3, 0.1)
assert ops.draw.stroke(samples=samples(down), pixel=pixel, erase="1") == {"FINISHED"}
assert alpha(layer, 0.0, 0.1) < 0.02, ("erased where the eraser crossed", alpha(layer, 0.0, 0.1))
assert alpha(layer, -0.3, 0.1) == before, "untouched elsewhere"
# The header's Erase does the same.
ops.draw.stroke(samples=samples(across), pixel=pixel)
wm.set_draw(raster_erase=True)
assert wm.draw_settings()["raster_erase"]
assert ops.draw.stroke(samples=samples(down), pixel=pixel) == {"FINISHED"}
assert alpha(layer, 0.0, 0.1) < 0.02
wm.set_draw(raster_erase=False)
# Erasing where nothing is painted changes nothing.
assert ops.draw.stroke(samples=samples(lambda u: (0.6, 0.6 - 0.2 * u)), pixel=pixel, erase="1") == {"CANCELLED"}
# Erasing all of it lets its tiles go.
layer, pixel = fresh()
ops.draw.stroke(samples=samples(lambda u: (-0.05 + 0.1 * u, 0.0), count=12), pixel=pixel)
assert layer.raster_tiles
ops.draw.preset_load(name="Marker")
tool("stabilizeWindow", 0)
wm.set_draw(line_width=0.3)
wide = []
for k in range(7):
    y = -0.3 + 0.1 * k
    wide.append(samples(lambda u, y=y: (-0.4 + 0.8 * u, y), count=40))
for s in wide:
    ops.draw.stroke(samples=s, pixel=pixel, erase="1")
assert layer.raster_tiles == [], ("wholly cleared tiles go", layer.raster_tiles[:3])

# --- Not on other frames ----------------------------------------------------------------------------------------------
layer, pixel = fresh()
oanim.data.document.frame_current = 5
assert ops.draw.stroke(samples=samples(across), pixel=pixel) == {"CANCELLED"}
oanim.data.document.frame_current = 0

# --- Save and open: the same pixels -----------------------------------------------------------------------------------
layer, pixel = fresh()
ops.draw.stroke(samples=samples(wavy, count=90), pixel=pixel)
ops.draw.stroke(samples=samples(down), pixel=pixel, erase="1")
layer.raster_show_tiles = True
kept = [layer.raster_pixel(-0.55 + 1.1 * i / 99.0, 0.1 + 0.002 * (i % 7)) for i in range(100)]
keys = [t[:2] for t in layer.raster_tiles]
folder = tempfile.mkdtemp()
path = os.path.join(folder, "raster.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
opened = oanim.data.layers.active
assert opened.type == "RASTER" and opened.raster_show_tiles
assert [t[:2] for t in opened.raster_tiles] == keys
assert [opened.raster_pixel(-0.55 + 1.1 * i / 99.0, 0.1 + 0.002 * (i % 7)) for i in range(100)] == kept, "exact"
assert opened.raster_info["strokes"] == 2
# Saved again unchanged: the same.
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
assert [oanim.data.layers.active.raster_pixel(-0.55 + 1.1 * i / 99.0, 0.1 + 0.002 * (i % 7)) for i in range(100)] == kept

# --- Copy and paste: the same pixels, into another file too ----------------------------------------------------------
layer, pixel = fresh()
ops.draw.stroke(samples=samples(wavy, count=90), pixel=pixel)
kept = [layer.raster_pixel(-0.55 + 1.1 * i / 99.0, 0.1 + 0.002 * (i % 7)) for i in range(100)]
keys = [t[:2] for t in layer.raster_tiles]
assert ops.layer.copy() == {"FINISHED"}
ops.wm.read_homefile(confirmed="1")
assert ops.layer.paste() == {"FINISHED"}
pasted = oanim.data.layers.active
assert pasted.type == "RASTER" and [t[:2] for t in pasted.raster_tiles] == keys, "its tiles"
assert [pasted.raster_pixel(-0.55 + 1.1 * i / 99.0, 0.1 + 0.002 * (i % 7)) for i in range(100)] == kept

# --- Resolution: resampled, the picture where it was ------------------------------------------------------------------
layer, pixel = fresh()
ops.draw.stroke(samples=samples(across), pixel=pixel)
assert ops.raster.resolution_set(percent="50") == {"FINISHED"}
info = layer.raster_info
assert abs(info["resolution"] - 50.0) < 1e-3 and abs(info["pixel_size"] - pixel * 2.0) < 1e-9, info
assert alpha(layer, 0.0, 0.1) > 0.8 and alpha(layer, 0.0, 0.3) == 0.0, alpha(layer, 0.0, 0.1)
assert ops.raster.resolution_set(percent="50") == {"CANCELLED"}, "already"
ops.ed.undo()
assert abs(layer.raster_info["resolution"] - 100.0) < 1e-3 and alpha(layer, 0.0, 0.1) > 0.95
# Match Camera: by the layer's scale (and its groups').
layer.scale_x = 0.5
layer.scale_y = 0.5
assert abs(layer.raster_info["camera_resolution"] - 50.0) < 1e-2, layer.raster_info
assert ops.raster.match_camera() == {"FINISHED"}
assert abs(layer.raster_info["resolution"] - 50.0) < 1e-2
assert ops.raster.match_camera() == {"CANCELLED"}, "already matched"
# Out of range: held to it.
assert ops.raster.resolution_set(percent="100000") == {"FINISHED"}
assert abs(layer.raster_info["resolution"] - 800.0) < 1e-2

# --- The tool bar: the Draw tool on a raster layer, remembered for raster layers ------------------------------------
layer, pixel = fresh()
wm.tool_follow_layer()
ops.wm.tool_draw(mode="FREEHAND")
wm.tool_follow_layer()
assert wm.tool() == "DRAW", ("the Draw tool is offered on a raster layer", wm.tool())
ops.layer.new()
wm.tool_follow_layer()
ops.wm.tool_select()
wm.tool_follow_layer()
oanim.data.layers.active = layer
wm.tool_follow_layer()
assert wm.tool() == "DRAW", ("raster layers keep their own tool", wm.tool())

# --- Other layers can't take a raster's settings ----------------------------------------------------------------------
ops.layer.new()
assert not ops.raster.match_camera.poll() and not ops.raster.resolution_set.poll()

print("test_raster: OK")
