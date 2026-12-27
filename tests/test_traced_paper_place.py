"""A Traced line's paper on the GPU lies where its painter's does (raster_traced.cc's grain_t): a picture `grainScale`
x 2 units tall keeping its own shape, upright, turned by `grainRotation`, tiled from the frame's top-left corner and
its rows from the top; where drawn smaller than its texels, read at a halving of the picture, the
second at most (traced_paper_level). The renderer reads it at each stamp corner's place (traced_line_dabs' gx, gy, in pictures across and down); it once stretched a picture to a
square and turned it upside down, so a wide or lopsided paper printed somewhere else than the painter's. Background runs have no GL, so this checks the places the shader
reads by; the shader was checked against the painter by renders.

Run with:  OpenAnimate --background --python tests/test_traced_paper_place.py
"""

import math
import pathlib
import struct
import tempfile
import zlib

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops


def png_write(path, width, height, grey):
    rows = b"".join(b"\x00" + bytes(grey[y * width:(y + 1) * width]) for y in range(height))

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))


# A paper twice as wide as it is tall, in a library of its own.
GW, GH = 64, 32
library = pathlib.Path(tempfile.mkdtemp(prefix="oanim_paper_")) / "library"
(library / "Grains").mkdir(parents=True)
png_write(str(library / "Grains" / "Wide Test.png"), GW, GH, [(x * 7 + y * 13) % 256 for y in range(GH) for x in range(GW)])
# And a large one, kept at its own size (more than 512 by 512 pixels' worth), so it is halved from its own pixels.
BW, BH = 1200, 600
png_write(str(library / "Grains" / "Big Test.png"), BW, BH, [(x * 5 + y * 11) % 256 for y in range(BH) for x in range(BW)])
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document
doc.frame_current = 0
ps = 2.0 / doc.height


def line_places(scale, rotation, name="Wide Test"):
    """A Traced line with the paper on, on a layer of its own: each stamp corner's (x, y, gx, gy)."""
    assert ops.layer.new() == {"FINISHED"}
    layer = oanim.data.layers.active
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    wm.set_draw(line_width=20.0 * ps, line_color=(0.1, 0.1, 0.1, 1.0))
    for k, v in {"dynamics": "{}", "spacing": 0.1, "grain": 1, "grainName": name,
                 "grainScale": scale, "grainRotation": rotation, "grainEachStamp": 1, "grainDepth": 1.0,
                 "drawStartTaper": 0.0, "drawEndTaper": 0.0, "stabilizeWindow": 0, "stabilizeSettle": 0}.items():
        tool(k, v)
    samples = ";".join("%r,%r,%r,%r,%r,%r" % ((20.0 + 6.0 * i) * ps, (30.0 * math.sin(i * 0.2)) * ps, 0.8, 0.012 * i,
                                              0.0, 0.0) for i in range(30))
    assert ops.draw.stroke(samples=samples, pixel=ps) == {"FINISHED"}
    assert layer.shape_brush(0)["grainName"] == name, layer.shape_brush(0)["grainName"]
    got = _oanim.traced_line_stamps(layer.id, 0)["grain"]
    assert len(got) > 20, len(got)
    return got


# Drawn larger than its texels (read between them, from each pixel's middle), and smaller: then read at the smallest
# halving still at least a texel a pixel (the second at most), nearest, from each pixel's corner by the frame's top-left.
for name, GW, GH, scale, rotation in (("Wide Test", GW, GH, 0.05, 0.0), ("Wide Test", GW, GH, 0.08, 0.7),
                                      ("Wide Test", GW, GH, 0.02, 0.0), ("Wide Test", GW, GH, 0.01, 0.3),
                                      ("Wide Test", GW, GH, 0.006, -0.5), ("Big Test", BW, BH, 0.1, 0.2),
                                      ("Big Test", BW, BH, 0.02, 0.4)):
    places = line_places(scale, rotation, name)
    # The painter's place for a point (layer pixels, y up): from the frame's top-left corner, across and down,
    # turned, into texels of the halving it reads.
    tile = scale * 2.0 / ps
    step, level = GH / tile, 0
    while step >= 2.0 and level < 2:  # traced_paper_level's PAPER_MOST_HALVINGS
        step, level = step * 0.5, level + 1
    lw, lh = max(GW >> level, 1), max(GH >> level, 1)
    left, top = doc.width / doc.height / ps, 1.0 / ps
    middle = 0.0 if step < 1.0 else 0.5
    c, s = math.cos(rotation), math.sin(rotation)
    for x, y, gx, gy in places:
        X, Y = x / ps + left - middle, top - y / ps - middle
        u, v = (X * c - Y * s) * step, (X * s + Y * c) * step
        # The renderer's place, in pictures of that halving, as its texels.
        assert abs(gx * lw - u) < 1e-3 * max(1.0, abs(u)) and abs(gy * lh - v) < 1e-3 * max(1.0, abs(v)), (
            scale, rotation, level, (x, y), (gx * lw, gy * lh), (u, v))
    print(name, scale, rotation, "level", level, "step %.3f" % step)
    if scale == 0.02 and name == "Big Test":
        # Shrunk past a quarter: still the second halving, several texels a pixel.
        assert level == 2 and step > 4.0, (level, step)

# Zoomed in, a line is stamped in a finer pixel (traced_line_pixel), and its paper is laid in those pixels too: read
# at the halving the painter would read at that size, each of those pixels as the painter reads it (grain_snap, by
# grain_cell from the finer pixels to the paper's), so a line zoomed in on shows the detail its paper has there, as a
# document that many times as big does. (Kept in the document's pixels, it showed as squares of them.)
for name, GW, GH, scale, rotation in (("Wide Test", 64, 32, 0.05, 0.0), ("Wide Test", 64, 32, 0.006, -0.5),
                                      ("Big Test", BW, BH, 0.1, 0.2)):
    line_places(scale, rotation, name)
    layer = oanim.data.layers.active
    whole = _oanim.traced_line_stamps(layer.id, 0)
    levels = []
    for fine in (1.0, 5.0, 23.0):
        pf = ps / fine
        tile = scale * 2.0 / pf
        step, level = GH / tile, 0
        while step >= 2.0 and level < 2:  # traced_paper_level's PAPER_MOST_HALVINGS
            step, level = step * 0.5, level + 1
        lw, lh = max(GW >> level, 1), max(GH >> level, 1)
        left, top = doc.width / doc.height / pf, 1.0 / pf
        middle = 0.0 if step < 1.0 else 0.5
        c, s = math.cos(rotation), math.sin(rotation)
        got = _oanim.traced_line_stamps(layer.id, 0, pixel=pf)
        assert got["grain_level"] == level, (name, fine, got["grain_level"], level)
        if fine == 1.0:
            assert whole["grain_level"] == level and whole["grain_snap"] == got["grain_snap"], (name, whole)
        assert got["grain_snap"] == (2 if step < 1.0 else 1), (name, fine, got["grain_snap"])
        m = got["grain_cell"]
        assert len(got["grain"]) > 20
        for x, y, gx, gy in got["grain"]:
            X, Y = x / pf + left - middle, top - y / pf - middle
            u, v = (X * c - Y * s) * step, (X * s + Y * c) * step
            assert abs(gx * lw - u) < 1e-3 * max(1.0, abs(u)) and abs(gy * lh - v) < 1e-3 * max(1.0, abs(v)), (
                name, fine, (x, y), (gx * lw, gy * lh), (u, v))
            # The cell takes the finer pixels to the paper's places.
            assert abs(m[0] * X + m[2] * Y - gx) < 1e-4 * max(1.0, abs(gx)), (name, fine, m, X, Y, gx)
            assert abs(m[1] * X + m[3] * Y - gy) < 1e-4 * max(1.0, abs(gy)), (name, fine, m, X, Y, gy)
        levels.append(level)
    # A paper drawn smaller than its texels at the document's size is read at a finer halving zoomed in.
    if levels[0] > 0:
        assert levels[-1] < levels[0], (name, levels)
    print(name, scale, "zoomed in: levels", levels)

# --- A texel a pixel on a large frame: each pixel its own texel, all across ----------------------------------------------
# Half of a 5000 pixel frame isn't a whole number of the document's units, so a pixel's corner lies on a texel's edge to a
# float's last digits, and read the texel before it up to 4096 pixels along and its own after.
png_write(str(library / "Grains" / "Own Texel.png"), 64, 64, [(x * 37 + y * 11) % 256 for y in range(64) for x in range(64)])
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}
doc.width, doc.height = 5000, 4800
assert ops.layer.new_raster() == {"FINISHED"}
layer = oanim.data.layers.active
ps = layer.raster_info["pixel_size"]
ops.draw.preset_load(name="Ink")
wm.set_draw(line_width=12.0 * ps, line_color=(0.0, 0.0, 0.0, 1.0))
for k, v in {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "antiAliasPx": 0.0, "rendering": 2, "grain": 1,
             "grainName": "Own Texel", "grainScale": 64 / 4800, "grainRotation": 0.0, "grainEachStamp": 0,
             "grainDepth": 1.0, "grainMode": 1, "drawStartTaper": 0.0, "drawEndTaper": 0.0, "stabilizeWindow": 0}.items():
    tool(k, v)
off = {}
for x0 in (300, 2300, 4000, 4400):
    rows = ";".join("%r,%r,1.0,%r" % ((x0 - 2500 + 10 * i + 0.5) * ps, 0.5 * ps, 0.01 * i) for i in range(21))
    assert ops.draw.stroke(samples=rows, pixel=ps) == {"FINISHED"}
    for x in range(x0 + 20, x0 + 180):
        got = layer.raster_pixel((x - 2500 + 0.5) * ps, 0.5 * ps)[3] * 255
        # The row just above the frame's middle, 2399 down.
        for lag in (-1, 0, 1):
            grey = ((x + lag) % 64 * 37 + 2399 % 64 * 11) % 256
            off.setdefault((x0, lag), []).append(min(abs(got - grey), abs(got - (255 - grey))))
for x0 in (300, 2300, 4000, 4400):
    assert max(off[x0, 0]) < 1.5, ("each pixel its own texel", x0, max(off[x0, 0]), max(off[x0, -1]), max(off[x0, 1]))

print("test_traced_paper_place: OK")
