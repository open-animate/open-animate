"""The grain's Boost Contrast (Emphasize) and how a line builds up to full (gpu/brush_dynamics.hh's brush_grain_amount,
gpu/raster_traced.cc's coverage), by our own numbers:

- Boost Contrast pushes the grain away from its mean by ten times the depth (clamped), takes Normal's lift from the
  mean, holds Subtract, Compare and Outline to the stamp's flow and pushes Outline's amount from the middle the same
  way; Height reads the grain as it is.
- Color Burn divides by no less than a 10000th, so paint a hair under full still burns under a black grain.
- The mean it pushes from is the picture's own and 1.5 of 255 more, on a painted line as in the numbers.
- A finished line with Edge Inside lies in whole 255ths, cut down: opacity 5, 15 and 30% at 12, 38 and 76.
- A line's coverage builds up in 15-bit steps rounded down, so overlapping soft stamps come a step short of full and
  stay there: Color Burn over a black paper at full depth shows it as about 0.69.

The GPU's half of the grain's modes is tests/test_brush_modes_gpu_window.py (in a window).

Run with:  OpenAnimate --background --python tests/test_brush_grain_contrast.py
"""

import pathlib
import struct
import tempfile
import zlib

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
GRAIN = {name: i for i, name in enumerate(("Normal", "Multiply", "Subtract", "Compare", "Outline", "Overlay",
                                           "ColorDodge", "ColorBurn", "HardMix", "Height"))}
amount = _oanim.brush_grain_amount


def close(a, b, tolerance=1e-4):
    return abs(a - b) < tolerance


def pushed(t, d, mean):
    return min(1.0, max(0.0, mean + 10.0 * d * (t - mean)))


# --- Boost Contrast ----------------------------------------------------------------------------------------------------
for mean in (0.5, 0.35):
    for d in (0.25, 0.5, 1.0):
        for t in (0.3, 0.48, 0.52, 0.6, 0.9):
            k = pushed(t, d, mean)
            for a in (0.3, 0.55, 0.8):
                got = amount(GRAIN["Normal"], a, t, d, 1.0, True, mean)
                assert close(got, min(1.0, a * (mean + 1.0 - k))), ("Normal lifted from the mean", mean, d, t, a, got)
                for flow in (1.0, 0.5):
                    got = amount(GRAIN["Subtract"], a, t, d, flow, True, mean)
                    assert close(got, max(0.0, a - flow * k)), ("Subtract held to the flow", mean, d, t, a, flow, got)
                    got = amount(GRAIN["Compare"], a, t, d, flow, True, mean)
                    assert close(got, min(a, flow * (1.0 - k))), ("Compare held to the flow", mean, d, t, a, flow, got)
                    got = amount(GRAIN["Outline"], a, t, d, flow, True, mean)
                    want = min(1.0, max(0.0, 0.5 + 10.0 * d * (a - 0.5) - flow * k))
                    assert close(got, want), ("Outline pushed from the middle", mean, d, t, a, flow, got, want)
                got = amount(GRAIN["Multiply"], a, t, d, 1.0, True, mean)
                assert close(got, a * (1.0 - k)), ("Multiply on the pushed grain", mean, d, t, a, got)
                assert close(amount(GRAIN["Height"], a, t, d, 1.0, True, mean),
                             amount(GRAIN["Height"], a, t, d, 1.0, False, mean)), "Height reads the grain as it is"
# At full depth all but a threshold: a 20th either side of the mean is black or white.
assert amount(GRAIN["Multiply"], 1.0, 0.56, 1.0, 1.0, True, 0.5) == 0.0
assert amount(GRAIN["Multiply"], 1.0, 0.44, 1.0, 1.0, True, 0.5) == 1.0
assert close(amount(GRAIN["Multiply"], 1.0, 0.53, 1.0, 1.0, True, 0.5), 0.2)

# --- Color Burn's least divisor ----------------------------------------------------------------------------------------
# Under a black grain at full depth (nothing left of the grain's white) paint a 32768th short of full burns to
# 1 - (1/32768) / 1e-4; any less is gone and full stays full.
assert close(amount(GRAIN["ColorBurn"], 1.0 - 1.0 / 32768.0, 1.0, 1.0, 1.0, False, 0.5), 1.0 - 1e4 / 32768.0, 1e-3)
assert amount(GRAIN["ColorBurn"], 0.999, 1.0, 1.0, 1.0, False, 0.5) == 0.0
assert amount(GRAIN["ColorBurn"], 1.0, 1.0, 1.0, 1.0, False, 0.5) == 1.0
# A boosted grain that takes everything has no least: paint short of full by a step is all gone.
assert amount(GRAIN["ColorBurn"], 1.0 - 1.0 / 32768.0, 0.9, 1.0, 1.0, True, 0.5) == 0.0
assert amount(GRAIN["ColorBurn"], 1.0, 0.9, 1.0, 1.0, True, 0.5) == 1.0
# Where the grain leaves some white, divided by it as before.
assert close(amount(GRAIN["ColorBurn"], 0.9, 0.5, 1.0, 1.0, False, 0.5), 1.0 - 0.1 / 0.5)


# --- Built up in 15-bit steps rounded down -----------------------------------------------------------------------------
def png_grey(width, height, value):
    rows = b"".join(b"\0" + bytes(value(x, y) for x in range(width)) for y in range(height))
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


library = pathlib.Path(tempfile.mkdtemp(prefix="oanim_grain_contrast_"))
(library / "Brush Shapes").mkdir()
(library / "Grains").mkdir()
(library / "Grains" / "Black.png").write_bytes(png_grey(16, 16, lambda x, y: 0))
(library / "Grains" / "Near.png").write_bytes(png_grey(16, 16, lambda x, y: 120 if y < 8 else 136))
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def soft_line(**settings):
    """A soft 20 pixel line along y = 0.5 from x = 0 to 116 on a fresh raster layer: the layer and its pixel size."""
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=20.0 * ps, line_color=(1.0, 0.0, 0.0, 1.0))
    base = {"dynamics": "{}", "spacing": 0.1, "falloff": 1, "antiAliasPx": 1.0, "flow": 1.0, "jitter": 0.0,
            "roundness": 1.0, "rendering": 2, "blend": 0, "minWidthPx": 0.0, "taperOn": 0, "fadeOn": 0,
            "taperBySpeed": 0, "ribbon": 0, "scattering": 0, "shapeDynamics": 0, "colorDynamics": 0,
            "opacityJitter": 0, "grain": 0, "dual": ""}
    base.update(settings)
    for key, value in base.items():
        tool(key, value)
    rows = ";".join("%r,%r,1.0,%r" % (4.0 * i * ps, 0.5 * ps, 0.01 * i) for i in range(30))
    assert ops.draw.stroke(samples=rows, pixel=ps) == {"FINISHED"}
    return layer, ps


# Its middle is a hair under full, so the black grain's Color Burn leaves about 0.69 of it, all along.
layer, ps = soft_line(grain=1, grainName="Black", grainScale=1.0, grainDepth=1.0, grainMode=GRAIN["ColorBurn"])
for i in (30, 50, 70):
    a = layer.raster_pixel((i + 0.5) * ps, 0.5 * ps)[3]
    assert close(a, 1.0 - 1e4 / 32768.0, 2e-3), ("a step short of full", i, a)
# Without the grain the same line looks full.
layer, ps = soft_line()
assert layer.raster_pixel(50.5 * ps, 0.5 * ps)[3] > 0.999


# --- Pushed from the picture's mean and a step and a half more ------------------------------------------------------
# A paper half 120, half 136 (its ink 135 and 119, mean 127) at depth 0.3, its slope 3: 128.5 + 3 (t - 128.5) is taken
# off, 148 or 100. A texel a pixel.
layer, ps = soft_line(falloff=0, antiAliasPx=0.0, edgeInside=1, grain=1, grainName="Near", grainScale=16 / 1080, grainDepth=0.3,
                      grainEmphasize=1, grainMode=GRAIN["Multiply"])
got = sorted({round(255 * layer.raster_pixel((i + 0.5) * ps, (j + 0.5) * ps)[3], 1) for i in range(20, 90) for j in range(-6, 7)})
assert got == [107.0, 155.0], got

# --- Whole 255ths, cut down ------------------------------------------------------------------------------------------
for opacity, level in ((0.05, 12), (0.15, 38), (0.3, 76), (1.0, 255)):
    layer, ps = soft_line(falloff=0, antiAliasPx=0.0, edgeInside=1, drawOpacity=opacity)
    got = 255 * layer.raster_pixel(50.5 * ps, 0.5 * ps)[3]
    assert close(got, level, 0.05), (opacity, got, level)

print("brush grain contrast ok")
