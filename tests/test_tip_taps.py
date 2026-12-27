"""How a picture tip is read (gpu/raster_traced.cc's tip_level, tip_copies_most and tip_sample; the brush shader's
traced_tip in gpu/gpu_device_gl.cc is the twin): a picture keeps its own proportions, its longer side the brush's size,
before Roundness; with Anti-aliasing each pixel is the mean of four taps, its middle, half a pixel left of it, half a
pixel up and both, along the canvas's axes however the stamp is turned, each the texel it falls in or nothing past the
picture's edge; under 2 px of Anti-aliasing from the picture itself however small the stamp, from there from its half or
its quarter by the stamp's size and the Anti-aliasing, never less, those kept at their own size in its middle where a
side halves unevenly; with Anti-aliasing 0 one tap at the pixel's middle from the picture itself, and a flipped stamp on
whole pixels.

The GPU's half needs a window: tests/test_tip_taps_window.py, and the uneven picture's here.

Run with:  OpenAnimate --background --python tests/test_tip_taps.py
"""

import math
import pathlib
import struct
import tempfile
import zlib

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
Q = 1.0 / 255.0


def png_grey(width, height, value):
    rows = b"".join(b"\0" + bytes(value(x, y) for x in range(width)) for y in range(height))
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


library = pathlib.Path(tempfile.mkdtemp(prefix="oanim_tip_taps_"))
shapes = library / "Brush Shapes"
shapes.mkdir()
# Black covers, white doesn't. Single-texel checks: any halving of them is an even grey.
(shapes / "Checks256.png").write_bytes(png_grey(256, 256, lambda x, y: 0 if (x + y) % 2 == 0 else 255))
# Checks 4 texels a side: still apart in its quarter, an even grey from its eighth.
(shapes / "Blocks256.png").write_bytes(png_grey(256, 256, lambda x, y: 0 if (x // 4 + y // 4) % 2 == 0 else 255))
# Dark up to 53 of its 100 texels, across and down.
(shapes / "Left.png").write_bytes(png_grey(100, 100, lambda x, y: 0 if x < 53 else 255))
(shapes / "Top.png").write_bytes(png_grey(100, 100, lambda x, y: 0 if y < 53 else 255))
# Not square: a picture twice as wide as high, and one half again as high as wide, all dark.
(shapes / "Wide.png").write_bytes(png_grey(80, 40, lambda x, y: 0))
(shapes / "Tall.png").write_bytes(png_grey(30, 45, lambda x, y: 0))
(shapes / "Uneven.png").write_bytes(png_grey(64, 47, lambda x, y: 0))
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def one_stamp(name, width_px, aa, **settings):
    """One stamp of picture `name`, `width_px` across, its middle on a pixel's middle: the layer, pixel size, stamp."""
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=width_px * ps, line_color=(0.0, 0.0, 0.0, 1.0))
    base = {"dynamics": "{}", "spacing": 5.0, "falloff": 0, "antiAliasPx": aa, "flow": 1.0, "jitter": 0.0,
            "roundness": 1.0, "rendering": 2, "blend": 0, "minWidthPx": 0.0, "taperOn": 0, "fadeOn": 0,
            "taperBySpeed": 0, "ribbon": 0, "scattering": 0, "shapeDynamics": 0, "colorDynamics": 0,
            "opacityJitter": 0, "grain": 0, "dual": "", "name": name, "flipXMode": 0, "flipYMode": 0,
            "tipAngle": 0.0}
    base.update(settings)
    for k, v in base.items():
        tool(k, v)
    rows = ";".join("%r,%r,1.0,%r" % (x * ps, y * ps, 0.01 * i) for i, (x, y) in enumerate([(150.5, 0.5),
                                                                                             (150.6, 0.5)]))
    assert ops.draw.stroke(samples=rows, pixel=ps) == {"FINISHED"}
    got, _ = _oanim.raster_traced_stamps()
    assert len(got) == 1, len(got)
    return layer, ps, dict(zip(("x", "y", "rx", "ry", "angle"), got[0][:5]))


def inner(layer, ps, s, margin=2):
    """The alphas of the pixels well inside the stamp."""
    out = []
    for j in range(math.floor(s["y"] - s["ry"]) + margin, math.floor(s["y"] + s["ry"]) - margin):
        for i in range(math.floor(s["x"] - s["rx"]) + margin, math.floor(s["x"] + s["rx"]) - margin):
            out.append(layer.raster_pixel((i + 0.5) * ps, (j + 0.5) * ps)[3])
    return out


# --- Proportions: the longer side the brush's size, Roundness on top -----------------------------------------------
_, _, s = one_stamp("Wide", 40.0, 1.0)
assert abs(s["rx"] - 20.0) < 1e-3 and abs(s["ry"] - 10.0) < 1e-3, ("a wide picture's stamp", s)
_, _, s = one_stamp("Tall", 40.0, 1.0)
assert abs(s["rx"] - 20.0 * 30.0 / 45.0) < 1e-3 and abs(s["ry"] - 20.0) < 1e-3, ("a tall picture's stamp", s)
_, _, s = one_stamp("Tall", 40.0, 1.0, roundness=1.5)
assert abs(s["rx"] - 30.0 * 30.0 / 45.0) < 1e-3 and abs(s["ry"] - 20.0) < 1e-3, ("stretched along by Roundness", s)
_, _, s = one_stamp("Checks256", 40.0, 1.0)
assert abs(s["rx"] - 20.0) < 1e-3 and abs(s["ry"] - 20.0) < 1e-3, ("a square picture's stamp", s)
# Filled all over, the wide one covers half the pixels a square one would.
layer, ps, s = one_stamp("Wide", 40.0, 1.0)
assert all(a > 1.0 - Q for a in inner(layer, ps, s)), "a dark picture covers its stamp"
print("proportions checked")


def is_grey(values):
    return all(abs(a - 0.5) < 2.0 * Q for a in values)


# --- The four taps: the pixel's middle, half a pixel left, half a pixel up, both -----------------------------------------
def column(layer, ps, xs, y=0.5):
    return [layer.raster_pixel((x + 0.5) * ps, y * ps)[3] for x in xs]


# 20 pixels across from x 140.5: the dark ends at 151.1. The pixel from 151 has its middle past it and its left taps
# short of it: half; its neighbours whole and nothing.
layer, ps, s = one_stamp("Left", 20.0, 1.5)
assert [round(a, 2) for a in column(layer, ps, (150, 151, 152))] == [1.0, 0.5, 0.0], column(layer, ps, (150, 151, 152))
# Dark from y -0.1 up: the pixel under it has its middle in the light and its upper taps in the dark.
layer, ps, s = one_stamp("Top", 20.0, 1.5)
got = [layer.raster_pixel(150.5 * ps, y * ps)[3] for y in (0.5, -0.5, -1.5)]
assert [round(a, 2) for a in got] == [1.0, 0.5, 0.0], got
# Turned half round, dark from 149.9 on: the taps still to the canvas's left, so the pixel from 149 has none in it.
layer, ps, s = one_stamp("Left", 20.0, 1.5, tipAngle=math.pi)
got = column(layer, ps, (149, 150, 151))
assert [round(a, 2) for a in got] == [0.0, 1.0, 1.0], got
# Past the picture's edges a tap reads nothing: a dark picture 60 pixels wide from 120.5 to 180.5 comes half strength
# over the pixel its left edge halves (only the middle taps on it), whole inside, and half over the one past its right
# edge's middle (only the left ones).
layer, ps, s = one_stamp("Wide", 59.0, 1.5)
got = column(layer, ps, (120, 121, 122, 179, 180))
assert [round(a, 2) for a in got[:1] + got[2:4]] == [0.0, 1.0, 1.0], got
print("taps checked")

# --- Flipped, with no Anti-aliasing: its left edge on a whole pixel, read half a pixel lower ------------------------------
layer, ps, s = one_stamp("Left", 20.0, 0.0)
got = column(layer, ps, (139, 141, 150, 151))
assert [a > 0.5 for a in got] == [False, True, True, False], ("its own place, dark up to 151.1", got)
layer, ps, s = one_stamp("Left", 20.0, 0.0, flipXMode=1)
# Its left edge at 140: dark from 149.4 to 160.
got = column(layer, ps, (148, 149, 159, 160))
assert [a > 0.5 for a in got] == [False, True, True, False], got
layer, ps, s = one_stamp("Left", 20.0, 1.5, flipXMode=1)
# With Anti-aliasing where it is: dark from 149.9 to 160.5.
got = column(layer, ps, (149, 150, 159, 160))
assert [round(a, 2) for a in got[:3]] == [0.0, 1.0, 1.0] and got[3] > 0.4, got
print("flips checked")

# --- Which copy: by the Anti-aliasing and the stamp's size -------------------------------------------------------------
# Under 2 px of Anti-aliasing the picture itself, however small the stamp.
for width in (20.0, 64.0, 160.0):
    layer, ps, s = one_stamp("Checks256", width, 1.5)
    got = inner(layer, ps, s)
    assert not is_grey(got), (width, "the picture itself")
    # Four taps a pixel, each a texel: quarters only.
    assert all(min(abs(a - k / 4.0) for k in range(5)) < 2.0 * Q for a in got), "means of four taps"
# At 2.5 px its half from 2 texels a pixel.
assert not is_grey(inner(*one_stamp("Checks256", 160.0, 2.5))), "1.6 texels a pixel: the picture itself"
assert is_grey(inner(*one_stamp("Checks256", 100.0, 2.5))), "2.56 texels a pixel: its half"
# At 3.5 px from 1 texel a pixel.
assert is_grey(inner(*one_stamp("Checks256", 160.0, 3.5))), "1.6 texels a pixel: its half already"
assert not is_grey(inner(*one_stamp("Checks256", 300.0, 3.5))), "larger than the picture: the picture itself"
# Squashed to 80 pixels across and 160 along: its copy goes by its longer side (1.6 texels a pixel, the picture
# itself), not its shorter (3.2, its half).
layer, ps, s = one_stamp("Checks256", 160.0, 2.5, roundness=0.5)
assert abs(s["ry"] - 40.0) < 1e-3, s
assert not is_grey(inner(layer, ps, s)), "squashed: by its longer side"
# Never less than its quarter: a stamp of 8 pixels with 5 px of Anti-aliasing would ask for an eighth or less (grey),
# but reads the quarter, its checks still apart.
layer, ps, s = one_stamp("Blocks256", 8.0, 5.0)
assert not is_grey(inner(layer, ps, s, margin=1)), "the smallest copy keeps its checks"
# A side that halves unevenly: the quarter of a dark picture 64 x 47 is 16 x 11 texels of 4 x 4, 3 rows left out and not
# made up by stretching the rest, but lying in its middle: 27.5 of its stamp's 29.375 pixels, from 14.25 to -13.25,
# where the picture itself goes from 15.19 to -14.19.
for aa, want in ((1.5, [1.0, 1.0, 1.0, 1.0, 0.5]), (5.0, [0.0, 1.0, 1.0, 0.5, 0.0])):
    layer, ps, s = one_stamp("Uneven", 40.0, aa)
    got = [layer.raster_pixel(150.5 * ps, (y + 0.5) * ps)[3] for y in (14, 13, -13, -14, -15)]
    assert [round(a, 2) for a in got] == want, ("an uneven side", aa, got)
# The same across a Stretched line, its picture lying along it either way.
def across(turn):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=40.0 * ps, line_color=(0.0, 0.0, 0.0, 1.0))
    for k, v in {"dynamics": "{}", "stabilizeWindow": 0, "name": "Uneven", "spacing": 0.5, "falloff": 0, "antiAliasPx": 5.0,
                 "flow": 1.0, "jitter": 0.0, "roundness": 1.0, "rendering": 2, "blend": 0, "taperOn": 0, "fadeOn": 0,
                 "scattering": 0, "shapeDynamics": 0, "ribbon": 1, "tipAngle": turn, "minWidthPx": 0.0, "grain": 0,
                 "stretchLength": 1.0, "stretchFit": 0}.items():
        tool(k, v)
    rows = ";".join("%r,%r,1.0,%r" % (x * ps, 0.5 * ps, 0.01 * i) for i, x in enumerate(range(0, 301, 10)))
    assert ops.draw.stroke(samples=rows, pixel=ps, live="0") == {"FINISHED"}
    return sum(layer.raster_pixel(150.5 * ps, (y + 0.5) * ps)[3] for y in range(-24, 25))


# (Its 47 rows across a line 40 wide: 44 of them, 37.4 pixels. Its 64 columns halve evenly: all 40.)
for turn, wide in ((0.0, 40.0), (0.5 * math.pi, 37.5)):
    got = across(turn)
    assert abs(got - wide) < 0.1, ("a Stretched uneven picture", turn, got)
print("copies checked")

# --- Anti-aliasing 0: one tap at the middle, from the picture itself --------------------------------------------------
layer, ps, s = one_stamp("Checks256", 80.0, 0.0)
got = inner(layer, ps, s)
assert all(a < Q or a > 1.0 - Q for a in got) and 0.2 < sum(got) / len(got) < 0.8, "sharp: each pixel one texel"
print("one tap checked")

# --- The uneven picture's copies on the GPU: a vector line of lone stamps, turned, against the same painted on the CPU ---
W, H = 320, 128
for turn, aa in ((0.0, 3.5), (0.5, 5.0)):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    vps = 2.0 / oanim.data.document.height
    ops.layer.new()
    art = oanim.data.layers.active
    ops.draw.preset_load(name="Ink")
    art.add_curve([(-129.629 * vps, -5.083 * vps), (130.371 * vps, 9.117 * vps)], fill=False)
    art.set_shape_style(0, line_width=40.0 * vps, line=(0.0, 0.0, 0.0, 1.0))
    ops.mesh.select_all()
    for k, v in {"dynamics": "{}", "spacing": 1.3, "falloff": 0, "antiAliasPx": aa, "flow": 1.0, "taperOn": 0,
                 "shapeDynamics": 0, "scattering": 0, "tipAngle": turn, "minWidthPx": 0.0, "grain": 0,
                 "name": "Uneven"}.items():
        assert ops.brush.setting_set(setting=k, value=str(v)) == {"FINISHED"}, k
    shot = _oanim.render_kept(W, H, 1.0 / vps, 0.0, 0.0, fresh=True)
    if shot is None:
        print("uneven copies on the GPU: no OpenGL here, skipped")
        break
    _oanim.traced_line_pictures(art.id, every=True, fresh=True)
    cpu = _oanim.traced_line_pictures_image(-W // 2, -H // 2, W, H)
    pairs = [(shot[0][(r * W + i) * 4 + 3], cpu[((H - 1 - r) * W + i) * 4 + 3]) for r in range(H) for i in range(W)]
    covered = sum(max(p) > 0 for p in pairs)
    off = sum(abs(a - b) > 2 for a, b in pairs)
    assert covered > 2000 and off <= 0.01 * covered, ("the GPU's uneven copies", turn, aa, off, covered)
else:
    print("uneven copies on the GPU checked")

print("test_tip_taps: OK")
