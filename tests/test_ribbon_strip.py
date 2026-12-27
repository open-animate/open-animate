"""A ribbon's slices as one strip (TracedStamp::end_x/end_y/end_dir): each slice's far edge where the next one starts, its
stretch of the picture bent to reach it, so round a curve the outer side of the band has no gaps between slices and
no seams. A solid picture laid as a wide ribbon round three quarters of a tight circle covers its band fully: on a
raster layer painted on the CPU, and in a window as a vector line drawn by the GPU.

Run with:  OpenAnimate --background --python tests/test_ribbon_strip.py
"""

import math
import pathlib
import struct
import tempfile
import zlib

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops

library = pathlib.Path(tempfile.mkdtemp(prefix="oanim_ribbon_strip_"))
(library / "Brush Shapes").mkdir()
rows = b"".join(b"\0" + bytes(0 for x in range(16)) for y in range(16))
chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
(library / "Brush Shapes" / "Solid.png").write_bytes(
    b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 16, 16, 8, 0, 0, 0, 0)) +
    chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}

# The band: a circle of radius 30 pixels, three quarters of it, 40 pixels across (10 to 50 from the middle).
R, WIDTH = 30.0, 40.0
ARC = [(R * math.cos(a), R * math.sin(a)) for a in (math.radians(d) for d in range(0, 271, 3))]
SETTINGS = (("stabilizeWindow", 0), ("name", "Solid"), ("ribbon", 1), ("scattering", 0), ("tipAngle", 0.0),
            ("dynamics", "{}"), ("falloff", 0), ("antiAliasPx", 1.0), ("flow", 1.0), ("jitter", 0.0),
            ("roundness", 1.0), ("rendering", 2), ("blend", 0), ("taperOn", 0), ("fadeOn", 0), ("shapeDynamics", 0),
            ("colorDynamics", 0), ("tipColor", 0), ("tipImageMode", 0), ("minWidthPx", 0.0))


def band_holes(alpha_at):
    """The band's pixels well inside it (4 pixels off each side, 30 degrees off each end) not fully covered."""
    holes = []
    for y in range(-52, 53):
        for x in range(-52, 53):
            cx, cy = x + 0.5, y + 0.5
            d = math.hypot(cx, cy)
            a = math.degrees(math.atan2(cy, cx)) % 360.0
            if 14.0 <= d <= 46.0 and 30.0 <= a <= 240.0:
                v = alpha_at(x, y)
                if v < 0.99:
                    holes.append((x, y, round(v, 3)))
    return holes


# On a raster layer: painted on the CPU.
ops.wm.read_homefile(confirmed="1")
oanim.data.document.frame_current = 0
assert ops.layer.new_raster() == {"FINISHED"}
ops.draw.preset_load(name="Ink")
layer = oanim.data.layers.active
ps = layer.raster_info["pixel_size"]
wm.set_draw(line_width=WIDTH * ps, line_color=(0.0, 0.0, 0.0, 1.0))
for k, v in SETTINGS:
    assert ops.brush.setting_set(setting=k, value=str(v), target="TOOL") == {"FINISHED"}, k
samples = ";".join("%r,%r,1.0,%r" % (x * ps, y * ps, i * 0.01) for i, (x, y) in enumerate(ARC))
assert ops.draw.stroke(samples=samples, pixel=ps, live="0") == {"FINISHED"}
got, _ = _oanim.raster_traced_stamps()
assert got and all(t[15] == 1 for t in got), "laid as ribbon slices, the picture along the line"
holes = band_holes(lambda x, y: layer.raster_pixel((x + 0.5) * ps, (y + 0.5) * ps)[3])
assert not holes, ("CPU: the band has gaps round the curve", len(holes), holes[:12])
# Outside the band, nothing: bent slices reach their neighbours, not past the band's sides.
for d in (6.0, 54.0):
    for deg in range(40, 231, 10):
        a = math.radians(deg)
        x, y = d * math.cos(a), d * math.sin(a)
        assert layer.raster_pixel(x * ps, y * ps)[3] < 0.02, ("CPU: painted past the band", d, deg)
print("ribbon strip on the CPU checked")

# A band wider than its curve (80 pixels round a radius of 30, a quarter circle): each slice's two edges cross at the
# circle's middle, inside the band. Past the crossing a pixel is behind both edges, in no slice: read as if it were
# between them it came out halfway along, across inside the band, and every slice painted the far side's middle.
# Nothing is laid there (225 degrees, 7 to 9 pixels out).
ops.wm.read_homefile(confirmed="1")
oanim.data.document.frame_current = 0
assert ops.layer.new_raster() == {"FINISHED"}
ops.draw.preset_load(name="Ink")
layer = oanim.data.layers.active
ps = layer.raster_info["pixel_size"]
wm.set_draw(line_width=80.0 * ps, line_color=(0.0, 0.0, 0.0, 1.0))
for k, v in SETTINGS:
    assert ops.brush.setting_set(setting=k, value=str(v), target="TOOL") == {"FINISHED"}, k
QUARTER = [(R * math.cos(a), R * math.sin(a)) for a in (math.radians(d) for d in range(0, 91, 3))]
samples = ";".join("%r,%r,1.0,%r" % (x * ps, y * ps, i * 0.01) for i, (x, y) in enumerate(QUARTER))
assert ops.draw.stroke(samples=samples, pixel=ps, live="0") == {"FINISHED"}
for d in (7.0, 8.0, 9.0):
    for deg in (215, 225, 235):
        a = math.radians(deg)
        v = layer.raster_pixel(d * math.cos(a) * ps, d * math.sin(a) * ps)[3]
        assert v < 0.02, ("CPU: a slice painted behind both its edges", d, deg, v)
print("a band wider than its curve checked")


# In a window: the same band as a vector line, drawn by the GPU.
def vector_band():
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    vps = 2.0 / doc.height
    ops.layer.new()
    art = oanim.data.layers.active
    ops.draw.preset_load(name="Ink")
    art.add_curve([(x * vps, y * vps) for x, y in ARC[::5]], fill=False)
    art.set_shape_style(0, line_width=WIDTH * vps, line=(0.0, 0.0, 0.0, 1.0))
    ops.mesh.select_all()
    for k, v in SETTINGS[1:]:
        assert ops.brush.setting_set(setting=k, value=str(v)) == {"FINISHED"}, k
    got = _oanim.render_kept(128, 128, 1.0 / vps, 0.0, 0.0, fresh=True)
    if got is None:
        return None
    pixels, _ = got
    # The picture's rows run down the screen, the document's y up: either way the band's middle is the circle's.
    return lambda x, y: max(pixels[((63 - y) * 128 + (64 + x)) * 4 + 3], pixels[((64 + y) * 128 + (64 + x)) * 4 + 3]) / 255.0


alpha_at = vector_band()
if alpha_at is not None:
    # The curve's points every 15 degrees: its Bezier strays a little off the circle, so 1.5 pixels more each side.
    holes = []
    for y in range(-52, 53):
        for x in range(-52, 53):
            cx, cy = x + 0.5, y + 0.5
            d = math.hypot(cx, cy)
            a = math.degrees(math.atan2(cy, cx)) % 360.0
            if 15.5 <= d <= 44.5 and 30.0 <= a <= 240.0 and alpha_at(x, y) < 0.99:
                holes.append((x, y, round(alpha_at(x, y), 3)))
    assert not holes, ("GPU: the band has gaps round the curve", len(holes), holes[:12])
    print("ribbon strip on the GPU checked")
else:
    print("no window: the GPU part skipped")

print("test_ribbon_strip: OK")
