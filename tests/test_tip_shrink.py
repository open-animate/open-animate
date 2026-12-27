"""A tip's picture larger than it is loaded at is shrunk with its colours weighted by their alpha (assets/brushes.cc,
brush_image_pixels): shrunk as they were, the colour of pixels that show nothing (white, in many pictures) bled into
the faint ones beside them, and a speckled ink tip laid as little as half its ink.

A 2048 square picture of black dots on see-through white (every other pixel each way) is loaded halved, each pixel of it
two dots and two see-through whites: black at half alpha, so as much ink as a 256 square picture all black at half
alpha, which is not shrunk. Shrunk as they were, its pixels were grey at half alpha, half the ink.

Run with:  OpenAnimate --background --python tests/test_tip_shrink.py
"""

import pathlib
import struct
import tempfile
import zlib

import oanim

wm, ops = oanim.wm, oanim.ops


def png_rgba(width, height, pixel):
    # (Its rows repeat every other one.)
    two = [b"\0" + b"".join(bytes(pixel(x, y)) for x in range(width)) for y in range(2)]
    rows = b"".join(two[y % 2] for y in range(height))
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


library = pathlib.Path(tempfile.mkdtemp(prefix="oanim_tip_shrink_"))
(library / "Brush Shapes").mkdir()
(library / "Brush Shapes" / "Dots.png").write_bytes(
    png_rgba(2048, 2048, lambda x, y: (0, 0, 0, 255) if (x + y) % 2 == 0 else (255, 255, 255, 0)))
(library / "Brush Shapes" / "Half.png").write_bytes(png_rgba(256, 256, lambda x, y: (0, 0, 0, 128)))
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def middle_alpha(name):
    """One stamp of the picture, 64 pixels across, on a fresh raster layer: its alpha in a 20 pixel square in the
    middle, averaged."""
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=64.0 * ps, line_color=(0.0, 0.0, 0.0, 1.0))
    settings = {"stabilizeWindow": 0, "name": name, "dynamics": "{}", "spacing": 5.0, "falloff": 0,
                "antiAliasPx": 1.0, "flow": 1.0, "jitter": 0.0, "roundness": 1.0, "rendering": 2, "blend": 0,
                "taperOn": 0, "fadeOn": 0, "scattering": 0, "shapeDynamics": 0, "colorDynamics": 0, "tipAngle": 0.0,
                "tipColor": 0, "tipImageMode": 1}
    for k, v in settings.items():
        tool(k, v)
    rows = ["%r,%r,1.0,%r" % (x * ps, 0.0, t) for x, t in ((100.0, 0.0), (100.5, 0.1))]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps, live="0") == {"FINISHED"}
    total = 0.0
    for dy in range(-10, 10):
        for dx in range(-10, 10):
            total += layer.raster_pixel((100.0 + dx + 0.5) * ps, (dy + 0.5) * ps)[3]
    return total / 400.0


half = middle_alpha("Half")
dots = middle_alpha("Dots")
assert 0.45 < half < 0.55, half
assert abs(dots - half) < 0.03, ("shrunk with its alpha", dots, half)

print("test_tip_shrink: ok")
