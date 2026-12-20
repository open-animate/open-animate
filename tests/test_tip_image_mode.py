"""A brush's Image Mode (BrushSettings::tip_image_mode, BrushTipImageMode): how its tip's pictures are read. A black
ring with a white middle on a see-through picture: Auto and Ink read its dark ring as ink in the line's colour and its
white middle as nothing; Color draws it as it is, the white middle too, and Tip Color then applies (the line's colour
in its whole shape, its colours times the line's, or its colours screened with the line's: black in the line's colour,
white kept). Painted on a raster layer by the Traced engine on the CPU; in a
window, a vector line drawn by the GPU the same way.

Run with:  OpenAnimate --background --python tests/test_tip_image_mode.py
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


def close(a, b, tolerance=2.0 * Q):
    return abs(a - b) < tolerance


def png_rgba(width, height, pixel):
    rows = b"".join(b"\0" + b"".join(bytes(pixel(x, y)) for x in range(width)) for y in range(height))
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def ring(x, y):
    r = math.hypot(x + 0.5 - 32.0, y + 0.5 - 32.0)
    if r < 20.0:
        return (255, 255, 255, 255)
    if r < 30.0:
        return (0, 0, 0, 255)
    return (0, 0, 0, 0)


library = pathlib.Path(tempfile.mkdtemp(prefix="oanim_image_mode_"))
(library / "Brush Shapes").mkdir()
(library / "Brush Shapes" / "Ring.png").write_bytes(png_rgba(64, 64, ring))
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def painted(**settings):
    """One stamp of the Ring, 64 pixels across (a picture pixel each), red, on a fresh raster layer."""
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=64.0 * ps, line_color=(1.0, 0.0, 0.0, 1.0))
    base = {"stabilizeWindow": 0, "name": "Ring", "dynamics": "{}", "spacing": 5.0, "falloff": 0, "antiAliasPx": 1.0,
            "flow": 1.0, "jitter": 0.0, "roundness": 1.0, "rendering": 2, "blend": 0, "taperOn": 0, "fadeOn": 0,
            "scattering": 0, "shapeDynamics": 0, "colorDynamics": 0, "tipAngle": 0.0, "tipColor": 0}
    base.update(settings)
    for k, v in base.items():
        tool(k, v)
    rows = ["%r,%r,1.0,%r" % (x * ps, 0.0, t) for x, t in ((100.0, 0.0), (100.5, 0.1))]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps, live="0") == {"FINISHED"}

    def at(dx):
        return layer.raster_pixel((100.0 + dx + 0.5) * ps, 0.5 * ps)
    # Its middle (white in the picture) and its ring (black), 25 pixels out.
    return at(0.0), at(25.0)


RED, WHITE, BLACK, NONE = (1.0, 0.0, 0.0, 1.0), (1.0, 1.0, 1.0, 1.0), (0.0, 0.0, 0.0, 1.0), None


def check(got, want, what):
    if want is NONE:
        assert got[3] < 2.0 * Q, (what, got)
    else:
        assert all(close(g, w) for g, w in zip(got, want)), (what, got, want)


# Auto: a grey picture is ink. Its black ring in the line's colour, its white middle nothing.
middle, edge = painted()
check(middle, NONE, "Auto: the white middle leaves nothing")
check(edge, RED, "Auto: the black ring in the line's colour")
# Ink: the same.
middle, edge = painted(tipImageMode=1)
check(middle, NONE, "Ink: the white middle leaves nothing")
check(edge, RED, "Ink: the ring in the line's colour")
# Color: as it is, the white middle drawn white.
middle, edge = painted(tipImageMode=2)
check(middle, WHITE, "Color: the white middle shows")
check(edge, BLACK, "Color: the ring its own black")
# Color with Tip Color's Use Line Color: the whole picture's shape (white middle too) in the line's colour.
middle, edge = painted(tipImageMode=2, tipColor=1)
check(middle, RED, "Color, Use Line Color: the middle in the line's colour")
check(edge, RED, "Color, Use Line Color: the ring in the line's colour")
# Color with Tint (Multiply): white takes the line's colour, black stays black.
middle, edge = painted(tipImageMode=2, tipColor=2)
check(middle, RED, "Color, Tint: white times red")
check(edge, BLACK, "Color, Tint: black stays black")
# Color with Tint (Screen): black takes the line's colour, white stays white.
middle, edge = painted(tipImageMode=2, tipColor=3)
check(middle, WHITE, "Color, Screen: white stays white")
check(edge, RED, "Color, Screen: black screened with red")

# The setting is held to its three modes and saved with a vector line's brush.
ops.wm.read_homefile(confirmed="1")
oanim.data.document.frame_current = 0
ops.layer.new()
art = oanim.data.layers.active
ps = 2.0 / oanim.data.document.height
art.add_curve([(-40.0 * ps, 0.0), (40.0 * ps, 0.0)], fill=False)
ops.mesh.select_all()
for value, want in (("2", 2), ("9", 2), ("-1", 0), ("1", 1)):
    assert ops.brush.setting_set(setting="tipImageMode", value=value) == {"FINISHED"}
    assert art.shape_brush(0)["tipImageMode"] == want, (value, art.shape_brush(0)["tipImageMode"])
saved = pathlib.Path(tempfile.mkdtemp(prefix="oanim_image_mode_file_")) / "mode.oanim"
assert ops.brush.setting_set(setting="tipImageMode", value="2") == {"FINISHED"}
assert ops.wm.save_as_mainfile(filepath=str(saved)) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=str(saved), confirmed="1") == {"FINISHED"}
art = [l for l in oanim.data.layers if l.shape_count][0]
assert art.shape_brush(0)["tipImageMode"] == 2

# In a window: a vector line of the Ring in Color mode, drawn by the GPU, shows its white middle; in Auto it doesn't.
def vector_pixels(mode, tip_color=0):
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    ps = 2.0 / doc.height
    ops.layer.new()
    art = oanim.data.layers.active
    ops.draw.preset_load(name="Ink")
    art.add_curve([(0.0, 0.0), (0.5 * ps, 0.0)], fill=False)
    art.set_shape_style(0, line_width=64.0 * ps, line=(1.0, 0.0, 0.0, 1.0))
    ops.mesh.select_all()
    for k, v in (("name", "Ring"), ("spacing", 5.0), ("falloff", 0), ("tipAngle", 0.0), ("taperOn", 0),
                 ("fadeOn", 0), ("scattering", 0), ("shapeDynamics", 0), ("colorDynamics", 0), ("dynamics", "{}"),
                 ("tipColor", tip_color), ("tipImageMode", mode)):
        assert ops.brush.setting_set(setting=k, value=str(v)) == {"FINISHED"}, k
    got = _oanim.render_kept(64, 64, 100.0, 0.0, 0.0, fresh=True)
    if got is None:
        return None
    pixels, _ = got

    def px(x, y):
        i = (y * 64 + x) * 4
        return tuple(c / 255.0 for c in pixels[i:i + 4])
    # Its middle, and its row right of the middle (the ring is in it, whatever size it is drawn at).
    return px(32, 32), [px(x, 32) for x in range(33, 64)]


auto = vector_pixels(0)
if auto is not None:
    auto_px, auto_row = auto
    # The ring: Auto's most opaque pixel right of the middle (its white middle leaves nothing there).
    ring = max(range(len(auto_row)), key=lambda i: auto_row[i][3])
    auto_ring = auto_row[ring]
    color_px = vector_pixels(2)[0]
    screen_px, screen_row = vector_pixels(2, tip_color=3)
    screen_ring = screen_row[ring]
    assert auto_px[3] < 0.05, ("GPU, Auto: the white middle leaves nothing", auto_px)
    assert auto_ring[0] > 0.9 and max(auto_ring[1:3]) < 0.1, ("GPU, Auto: the ring in the line's colour", auto_ring)
    assert color_px[3] > 0.95 and min(color_px[:3]) > 0.9, ("GPU, Color: the white middle shows", color_px)
    assert screen_px[3] > 0.95 and min(screen_px[:3]) > 0.9, ("GPU, Screen: the white middle stays white", screen_px)
    assert screen_ring[0] > 0.9 and max(screen_ring[1:3]) < 0.1, ("GPU, Screen: the ring in the line's colour",
                                                                   screen_ring)
    print("Image Mode on the GPU checked")
else:
    print("no window: the GPU part skipped")

print("test_tip_image_mode: OK")
