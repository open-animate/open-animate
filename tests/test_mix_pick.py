"""What a mixing stamp takes up (gpu/raster_traced.cc, mix_stamp and coat_update_mixing): Smudge takes up every pixel its
stamp touches alike, however faintly (PICK_EVEN), through its paper (PICK_THROUGH_PAPER: a pixel the stamp's paper holds
it back from counts only as far as the stamp lays there), and a spray's particles take up what is under their whole
place at once, before any of them is laid (PICK_BY_PLACE), so every particle of a place carries the same paint.

Run with:  OpenAnimate --background --python tests/test_mix_pick.py
"""

import json
import pathlib
import struct
import tempfile
import zlib
import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def fresh(extra=None):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=20.0 * ps, line_color=(0.0, 0.0, 1.0, 1.0))
    settings = {"dynamics": "{}", "spacing": 0.1, "falloff": 1, "antiAliasPx": 0.0, "flow": 1.0, "jitter": 0.0,
                "roundness": 1.0, "rendering": 2, "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0,
                "stabilizeWindow": 0, "wetPaint": 1, "rasterMode": 1, "rasterStrength": 1.0, "rasterWetness": 0.0,
                "rasterPull": 0.0, "rasterPressure": 0.0, "rasterBlur": 0.05, "rasterBlurFollows": 0,
                "rasterBlurSmooth": 0, "mixSpace": 0}
    settings.update(extra or {})
    for k, v in settings.items():
        tool(k, v)
    return layer, ps


def stroke(x0, x1, ps, y=0.5):
    rows = ["%r,%r,1.0,%r" % (x * ps, y * ps, 0.012 * i) for i, x in enumerate((x0, x1))]
    got = ops.draw.stroke(samples=";".join(rows), pixel=ps)
    assert got in ({"FINISHED"}, {"CANCELLED"}), got
    return _oanim.raster_traced_mixes()


GREEN = (0.0, 1.0, 0.0, 1.0)
RED = (1.0, 0.0, 0.0, 1.0)

# --- Every pixel touched alike ---------------------------------------------------------------------------------------
# A soft (Smooth) stamp 20 pixels wide over green, a 7 by 7 red square under its middle. Counted alike, the red is its
# 49 pixels of the ~314 the stamp touches, 0.16; weighed by the stamp's own coverage, its strong middle took up 0.4.
layer, ps = fresh()
_oanim.layer_raster_fill(layer.id, 0, -100, 300, 100, *GREEN)
_oanim.layer_raster_fill(layer.id, 97, -3, 104, 4, *RED)
r, g, b, a = stroke(100.5, 200.5, ps)[0]
assert 0.12 <= r <= 0.21 and abs(r + g - 1.0) < 0.02, ("taken up alike", r, g, b, a)

# --- A spray's place taken up at once --------------------------------------------------------------------------------
# Particles of 8 pixels, 6 a place, over red at Color Pickup 60%. Taken up one by one, each later particle of a place
# took up the blue the ones before it had just laid; taken up at once, every particle of a place carries the same.
COUNT = 6
layer, ps = fresh({"rasterStrength": 0.6, "falloff": 0, "scattering": 1, "scatterMode": 1, "particleUnit": 0,
                   "particleSize": 8.0 * ps, "count": COUNT, "countJitter": 0.0, "sprayBias": 0.0, "sprayFixed": 0,
                   "particleDirection": 0, "particleAngle": 0.0, "particleAngleRandom": 0, "particleAngleMin": 0.0,
                   "spacing": 0.5})
_oanim.layer_raster_fill(layer.id, 0, -100, 300, 100, *RED)
mixes = stroke(100.5, 140.5, ps)
assert len(mixes) >= 4 * COUNT and len(mixes) % COUNT == 0, len(mixes)
places = [mixes[i:i + COUNT] for i in range(0, len(mixes), COUNT)]
spread = max(max(abs(p[0] - q[0]) for q in place) for place in places for p in place)
assert spread < 1e-4, ("one place, one take", spread)
# And they do take up what they lay on: the first place lays 1 - 0.4^2 = 0.84 of the red, later ones less, having
# taken up blue the places before them laid.
assert abs(places[0][0][0] - 0.84) < 0.01 and min(place[0][0] for place in places) < 0.8, [place[0] for place in places]

# --- Through its paper -----------------------------------------------------------------------------------------------
# A paper of stripes 8 pixels wide, white and black, printed with each stamp at full depth (Multiply): a stamp lays
# nothing on the black ones. A red line laid through it over green leaves red stripes where the paper is white and green
# where it is black; a Smudge stamp through the same paper takes up only where it lays, the red. Counted alike it took
# up half green. Without its paper the same stamp still takes up both alike.
def png_grey(width, height, value):
    rows = b"".join(b"\0" + bytes(value(x, y) for x in range(width)) for y in range(height))
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


library = pathlib.Path(tempfile.mkdtemp(prefix="oanim_mix_pick_"))
(library / "Brush Shapes").mkdir()
(library / "Grains").mkdir()
(library / "Grains" / "Stripes.png").write_bytes(png_grey(16, 16, lambda x, y: 255 if x < 8 else 0))
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}


def striped(paper):
    layer, ps = fresh({"falloff": 0, "rasterMode": 0, "scattering": 0, "rasterStrength": 1.0, "spacing": 0.1})
    # Its tile 16 pixels, so each of the picture's pixels is one of the layer's.
    for k, v in {"grain": 1, "grainName": "Stripes", "grainScale": 8.0 * ps, "grainDepth": 1.0, "grainMode": 1,
                 "grainEachStamp": 1}.items():
        tool(k, v)
    _oanim.layer_raster_fill(layer.id, 0, -100, 300, 100, *GREEN)
    wm.set_draw(line_width=60.0 * ps, line_color=RED)
    stroke(20.5, 280.5, ps)
    seen = [layer.raster_pixel((x + 0.5) * ps, 0.5 * ps)[0] for x in range(96, 128)]
    assert seen == [1.0] * 8 + [0.0] * 8 + [1.0] * 8 + [0.0] * 8, ("red where the paper lets it through", seen)
    wm.set_draw(line_width=30.0 * ps, line_color=(0.0, 0.0, 1.0, 1.0))
    tool("rasterMode", 1)
    tool("grain", 1 if paper else 0)
    return stroke(140.5, 160.5, ps)[0]


r, g, b, a = striped(True)
assert r > 0.98 and g < 0.02, ("taken up where it lays", r, g, b, a)
r, g, b, a = striped(False)
assert 0.4 < r < 0.6 and abs(r + g - 1.0) < 0.02, ("without its paper, alike", r, g, b, a)

print("test_mix_pick: ok")
