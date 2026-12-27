"""A large picture tip, as it is loaded and read. A 2048 pixel picture of one-pixel lines four pixels apart, too big to
load whole (brush_image_pixels), stamped 100 pixels across:

- With Anti-aliasing on, the stamp is read from copies made smaller: greys, as much ink as the picture has.
- Without Anti-aliasing a stamp reads the picture at its own size (brush_tip_images), the texel each pixel falls in:
  every pixel the line's full colour or nothing, about a quarter of them full.

And a strip of such lines four times too long to load, made a quarter as long: each of its pixels is the mean of the
four by four it stands for, a quarter grey (image_shrunk's area average; a linear filter reads only the middle two of
each four, and missed every line).

Run with:  OpenAnimate --background --python tests/test_tip_full_size.py
"""

import pathlib
import struct
import tempfile
import zlib

import oanim
from oanim import _oanim

ops = oanim.ops
SIZE = 2048
LONG, NARROW = 16384, 64


def png_lines(width, height):
    """Black one-pixel lines four pixels apart, see-through between (an 8-bit RGBA PNG)."""
    row = b"\0" + b"".join(b"\x00\x00\x00\xff" if x % 4 == 0 else b"\x00\x00\x00\x00" for x in range(width))
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(row * height)) + chunk(b"IEND", b""))


library = pathlib.Path(tempfile.mkdtemp(prefix="oanim_tip_full_"))
(library / "Brush Shapes").mkdir()
(library / "Brush Shapes" / "Lines.png").write_bytes(png_lines(SIZE, SIZE))
(library / "Brush Shapes" / "Strip.png").write_bytes(png_lines(LONG, NARROW))
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def stamp_alphas(anti_alias):
    """One stamp of Lines, 100 pixels across, black on a fresh raster layer: the alpha of each pixel along its middle
    row, the 80 pixels nearest its centre."""
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    oanim.wm.set_draw(line_width=100.0 * ps, line_color=(0.0, 0.0, 0.0, 1.0))
    for k, v in {"stabilizeWindow": 0, "name": "Lines", "dynamics": "{}", "spacing": 5.0, "falloff": 0,
                 "antiAliasPx": anti_alias, "flow": 1.0, "jitter": 0.0, "roundness": 1.0, "rendering": 2, "blend": 0,
                 "taperOn": 0, "fadeOn": 0, "scattering": 0, "shapeDynamics": 0, "colorDynamics": 0, "tipAngle": 0.0,
                 "tipColor": 0, "tipImageMode": 1}.items():
        tool(k, v)
    rows = ["%r,%r,1.0,%r" % (x * ps, 0.0, t) for x, t in ((100.0, 0.0), (100.5, 0.1))]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps, live="0") == {"FINISHED"}
    out = []
    for dx in range(-40, 40):
        p = layer.raster_pixel((100.0 + dx + 0.5) * ps, 0.5 * ps)
        out.append(0.0 if p is None else p[3])
    return out


crisp = stamp_alphas(0.0)
full = sum(1 for a in crisp if a > 0.98)
grey = [round(a, 3) for a in crisp if 0.02 < a < 0.98]
assert not grey, ("a crisp picture laid grey without Anti-aliasing", grey[:12])
assert 12 <= full <= 28, ("about a quarter of the pixels should be the line's full colour", full)

soft = stamp_alphas(1.5)
mean = sum(soft) / len(soft)
assert any(0.05 < a < 0.95 for a in soft), ("with Anti-aliasing the picture is read from its smaller copies", soft[:20])
assert 0.15 < mean < 0.35, ("the smaller copies keep the picture's ink, a quarter", mean, soft[:12])

width, height, cover = _oanim.brush_tip_coverage("Strip", 0)
assert (width, height) == (LONG // 4, NARROW // 4), ("a strip loaded a quarter as long", width, height)
assert all(abs(c - 64) <= 1 for c in cover), ("each pixel the mean of those it stands for", sorted(set(cover)))
print("test_tip_full_size: OK", full, "of 80 full without Anti-aliasing; %.3f mean with" % mean)
