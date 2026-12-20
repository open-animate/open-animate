"""How a picture tip is read (gpu/raster_traced.cc's tip_level, tip_copies_most and tip_sample; the brush shader's
traced_tip in gpu/gpu_device_gl.cc is the twin): a picture keeps its own proportions, its longer side the brush's size,
before Roundness; with Anti-aliasing each pixel is the mean of four taps a quarter pixel either way, each the texel it
falls in, from the copy of the picture the stamp's size asks for (halved once for the taps, further from 1.2 px of
Anti-aliasing each time it doubles, never under 32 texels, a picture of 64 or fewer never halved); with Anti-aliasing
0 one tap at the pixel's middle from the picture itself.

The GPU's half needs a window: tests/test_tip_taps_window.py.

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
(shapes / "Checks64.png").write_bytes(png_grey(64, 64, lambda x, y: 0 if (x + y) % 2 == 0 else 255))
# Checks 32 texels a side: kept by halvings down to 8 texels across, an even grey from 4.
(shapes / "Blocks256.png").write_bytes(png_grey(256, 256, lambda x, y: 0 if (x // 32 + y // 32) % 2 == 0 else 255))
# Not square: a picture twice as wide as high, and one half again as high as wide, all dark.
(shapes / "Wide.png").write_bytes(png_grey(80, 40, lambda x, y: 0))
(shapes / "Tall.png").write_bytes(png_grey(30, 45, lambda x, y: 0))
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
            "opacityJitter": 0, "grain": 0, "dual": "", "name": name, "flipXMode": 0, "flipYMode": 0}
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


# --- Which copy: by the stamp's size, halved once for the taps --------------------------------------------------------
# 256 texels on 64 pixels: 4 a pixel, 2 a tap, so the first halving (an even grey).
layer, ps, s = one_stamp("Checks256", 64.0, 1.0)
assert is_grey(inner(layer, ps, s)), "64 pixels: the halved copy"
# On 160 pixels, 1.6 a pixel: the picture itself, its checks showing through the taps.
layer, ps, s = one_stamp("Checks256", 160.0, 1.0)
got = inner(layer, ps, s)
assert not is_grey(got), "160 pixels: the picture itself"
# Four taps a pixel, each a texel: quarters only.
assert all(min(abs(a - k / 4.0) for k in range(5)) < 2.0 * Q for a in got), "means of four taps"
assert any(2.0 * Q < a < 1.0 - 2.0 * Q for a in got), "taps that differ"
# Squashed to 50 pixels across and 100 along: its copy goes by its longer side (2.56 texels a pixel, the picture
# itself), not its shorter (5.12, halved).
layer, ps, s = one_stamp("Checks256", 100.0, 1.0, roundness=0.5)
assert abs(s["ry"] - 25.0) < 1e-3, s
assert not is_grey(inner(layer, ps, s)), "squashed: by its longer side"
# On 100 pixels (2.56 a pixel) the picture itself at 1 px of Anti-aliasing; from 1.2 px a halving further each time
# it doubles, so at 2.4 px the halved copy.
layer, ps, s = one_stamp("Checks256", 100.0, 1.0)
assert not is_grey(inner(layer, ps, s)), "100 pixels, 1 px: the picture itself"
layer, ps, s = one_stamp("Checks256", 100.0, 2.4)
assert is_grey(inner(layer, ps, s)), "100 pixels, 2.4 px: halved once more"
assert abs(_oanim.brush_edge_tip_read(2.4) - 1.0) < 1e-4 and _oanim.brush_edge_tip_read(1.0) == 0.0
# A picture of 64 texels or fewer is never halved: on 16 pixels (4 texels a pixel) its checks still show.
layer, ps, s = one_stamp("Checks64", 16.0, 1.0, minWidthPx=0.0)
assert not is_grey(inner(layer, ps, s, margin=1)), "a 64-texel picture read whole"
# Never under 32 texels: a stamp of 8 pixels with 5 px of Anti-aliasing would ask for the 4-texel copy (grey), but
# reads the 32-texel one, its checks still apart.
layer, ps, s = one_stamp("Blocks256", 8.0, 5.0)
assert not is_grey(inner(layer, ps, s, margin=0)), "the smallest copy keeps its checks"
print("copies checked")

# --- Anti-aliasing 0: one tap at the middle, from the picture itself --------------------------------------------------
layer, ps, s = one_stamp("Checks256", 80.0, 0.0)
got = inner(layer, ps, s)
assert all(a < Q or a > 1.0 - Q for a in got) and 0.2 < sum(got) / len(got) < 0.8, "sharp: each pixel one texel"
print("one tap checked")

print("test_tip_taps: OK")
