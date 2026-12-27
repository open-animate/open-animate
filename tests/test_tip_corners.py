"""A picture tip that fills its picture keeps its corners when it is turned: they reach further from the stamp's middle than
its sides do. A solid square turned an eighth of a turn, on a raster layer.

Run with:  OpenAnimate --background --python tests/test_tip_corners.py
"""

import math
import pathlib
import struct
import tempfile
import zlib

import oanim

wm, ops = oanim.wm, oanim.ops


def png(width, height):
    rows = b"".join(b"\0" + bytes((0, 0, 0, 255)) * width for _ in range(height))
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


library = pathlib.Path(tempfile.mkdtemp(prefix="oanim_corners_"))
(library / "Brush Shapes").mkdir()
(library / "Brush Shapes" / "Square.png").write_bytes(png(64, 64))
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}

for angle in (0.0, math.pi / 4, 0.5):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=100.0 * ps, line_color=(0.0, 0.0, 0.0, 1.0))
    for k, v in {"stabilizeWindow": 0, "name": "Square", "dynamics": "{}", "spacing": 5.0, "falloff": 0, "flow": 1.0,
                 "jitter": 0.0, "roundness": 1.0, "rendering": 2, "taperOn": 0, "fadeOn": 0, "scattering": 0,
                 "shapeDynamics": 0, "colorDynamics": 0, "tipAngle": angle}.items():
        assert ops.brush.setting_set(setting=k, value=str(v), target="TOOL") == {"FINISHED"}, k
    assert ops.draw.stroke(samples="0,0,1,0;0,0,1,0.1", pixel=ps, live="0") == {"FINISHED"}
    ca, sa = math.cos(angle), math.sin(angle)
    # A little inside each corner, and just past it.
    for sx in (-1, 1):
        for sy in (-1, 1):
            for r, solid in ((47.0, True), (53.0, False)):
                x, y = sx * r, sy * r
                got = layer.raster_pixel((x * ca - y * sa) * ps, (x * sa + y * ca) * ps)[3]
                assert (got > 0.95) if solid else (got < 0.05), (angle, sx, sy, r, got)

print("tip_corners: ok")
