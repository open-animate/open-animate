"""A tip whose picture is mostly empty around its ink: a stamp looks only at the pixels its ink can reach (TracedTip's
ink_x0 and the others in src/gpu/raster_traced.cc), and paints them as one that looks at the whole picture does. Each
stamp is painted twice, from a picture with a small patch of ink off its middle, and from the same picture with a dot too
faint to matter in each corner, which makes its ink reach every edge: turned, flipped, squashed, at several sizes, with
Anti-aliasing and without.

Run with:  OpenAnimate --background --python tests/test_tip_ink_box.py
"""

import math
import pathlib
import struct
import tempfile
import zlib

import oanim

wm, ops = oanim.wm, oanim.ops


def png_rgba(width, height, pixel):
    rows = b"".join(b"\0" + b"".join(bytes(pixel(x, y)) for x in range(width)) for y in range(height))
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


SIDE = 64


def patch(x, y):
    # Right of the middle and above it, no two of its sides alike.
    return (0, 0, 0, 255) if 35 <= x < 45 and 17 <= y < 30 else (0, 0, 0, 0)


def framed(x, y):
    return (0, 0, 0, 1) if x in (0, SIDE - 1) and y in (0, SIDE - 1) else patch(x, y)


library = pathlib.Path(tempfile.mkdtemp(prefix="oanim_ink_box_"))
(library / "Brush Shapes").mkdir()
(library / "Brush Shapes" / "Patch.png").write_bytes(png_rgba(SIDE, SIDE, patch))
(library / "Brush Shapes" / "Framed.png").write_bytes(png_rgba(SIDE, SIDE, framed))
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}


def stamp(name, size, **settings):
    """One stamp `size` pixels across: the pixels within .8 of its half size of its middle, clear of the corners."""
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=size * ps, line_color=(1.0, 0.0, 0.0, 1.0))
    base = {"stabilizeWindow": 0, "name": name, "dynamics": "{}", "spacing": 5.0, "falloff": 0, "antiAliasPx": 1.0,
            "flow": 1.0, "jitter": 0.0, "roundness": 1.0, "rendering": 2, "blend": 0, "taperOn": 0, "fadeOn": 0,
            "scattering": 0, "shapeDynamics": 0, "colorDynamics": 0, "tipAngle": 0.0, "tipColor": 0}
    base.update(settings)
    for k, v in base.items():
        assert ops.brush.setting_set(setting=k, value=str(v), target="TOOL") == {"FINISHED"}, (k, v)
    rows = ["%r,%r,1.0,%r" % (x * ps, 0.0, t) for x, t in ((100.3, 0.0), (100.8, 0.1))]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps, live="0") == {"FINISHED"}
    reach = int(0.4 * size)
    step = max(reach // 24, 1)
    out = {}
    for y in range(-reach, reach + 1, step):
        for x in range(-reach, reach + 1, step):
            if x * x + y * y <= reach * reach:
                out[x, y] = layer.raster_pixel((100.5 + x) * ps, (0.5 + y) * ps)
    return out


ways = [{}, {"tipAngle": 0.5}, {"tipAngle": 2.0}, {"tipAngle": -1.1}, {"flipX": 1}, {"flipY": 1},
        {"flipX": 1, "flipY": 1, "tipAngle": 0.8}, {"roundness": 0.5, "tipAngle": 0.6}]
for size in (9.0, 31.0, 90.0):
    for edge in (0.0, 1.0, 3.0):
        for way in ways:
            of = dict(way, antiAliasPx=edge)
            if any(k in of for k in ("flipX", "flipY", "roundness")):
                of["shapeDynamics"] = 1
            small, whole = stamp("Patch", size, **of), stamp("Framed", size, **of)
            assert any(p and p[3] > 0.2 for p in small.values()), ("no ink", size, of)
            wrong = [(at, small[at], whole[at]) for at in small if small[at] != whole[at]]
            assert not wrong, (size, of, len(wrong), wrong[:3])

print("tip ink box: ok")
