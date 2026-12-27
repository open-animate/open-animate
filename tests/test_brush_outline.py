"""The Draw tool's cursor in the brush's own shape (brush_outline in editors/brush_outline.cc): its outline lies round the
pixels one stamp really paints, whatever the tip's picture, thickness, flip and angle, turned to the way the line runs for a
brush that follows it; a circle for a round brush and one that sprays; specks left out and large holes kept.

Run with:  OpenAnimate --background --python tests/test_brush_outline.py
"""

import math
import pathlib
import struct
import tempfile
import zlib

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops


def png_grey(width, height, value):
    rows = b"".join(b"\0" + bytes(value(x, y) for x in range(width)) for y in range(height))
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


SHAPES = {
    # An L, so that every turn and flip shows; a 2:1 bar; a ring; a disc with specks round it.
    "Corner": (100, 100, lambda x, y: x < 40 or (y < 30 and x < 90)),
    "Wide": (80, 40, lambda x, y: True),
    "Ring": (100, 100, lambda x, y: 25 < math.hypot(x - 49.5, y - 49.5) < 48),
    # Grain: small dots all over a disc.
    "Grain": (200, 200, lambda x, y: math.hypot(x - 99.5, y - 99.5) < 90 and x % 12 < 5 and y % 12 < 5),
    "Specks": (200, 200, lambda x, y: math.hypot(x - 99.5, y - 99.5) < 60 or (x % 45 == 3 and y % 45 == 3)),
}
library = pathlib.Path(tempfile.mkdtemp(prefix="oanim_brush_outline_"))
(library / "Brush Shapes").mkdir()
for name, (w, h, ink) in SHAPES.items():
    (library / "Brush Shapes" / (name + ".png")).write_bytes(png_grey(w, h, lambda x, y: 0 if ink(x, y) else 255))
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}


def tool(**settings):
    for setting, value in settings.items():
        assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


BASE = {"dynamics": "{}", "spacing": 5.0, "falloff": 0, "antiAliasPx": 1.0, "flow": 1.0, "jitter": 0.0, "roundness": 1.0,
        "rendering": 2, "blend": 0, "minWidthPx": 0.0, "taperOn": 0, "fadeOn": 0, "taperBySpeed": 0, "ribbon": 0,
        "scattering": 0, "shapeDynamics": 0, "colorDynamics": 0, "tipAngle": 0.0, "opacityJitter": 0, "grain": 0,
        "dual": "", "flipXMode": 0, "flipYMode": 0, "stabilizeWindow": 0, "thicknessOneSide": 0, "align": 0,
        "drawFollowPen": 0, "edgeInside": 1}


def inside(loops, x, y):
    """Even and odd, so a hole's loop takes away."""
    hit = False
    for loop in loops:
        for (x0, y0), (x1, y1) in zip(loop, loop[1:] + loop[:1]):
            if (y0 > y) != (y1 > y) and x < x0 + (y - y0) / (y1 - y0) * (x1 - x0):
                hit = not hit
    return hit


def away(loops, x, y):
    """How far (x, y) is from the outline."""
    least = 1e9
    for loop in loops:
        for (x0, y0), (x1, y1) in zip(loop, loop[1:] + loop[:1]):
            dx, dy = x1 - x0, y1 - y0
            t = min(max(((x - x0) * dx + (y - y0) * dy) / (dx * dx + dy * dy or 1.0), 0.0), 1.0)
            least = min(least, math.hypot(x - x0 - t * dx, y - y0 - t * dy))
    return least


def checked(what, way=0.0, half=20.0, **settings):
    """One stamp of a line running `way` against the outline: its pixels in it, those out of it empty."""
    ops.wm.read_homefile(confirmed="1")
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=2.0 * half * ps, line_color=(0.0, 0.0, 0.0, 1.0))
    tool(**{**BASE, **settings})
    x, y = 60.3, 0.7
    rows = ["%r,%r,1.0,%r" % ((x + 10.0 * i * math.cos(way)) * ps, (y + 10.0 * i * math.sin(way)) * ps, 0.01 * i)
            for i in range(4)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
    stamps, _seed = _oanim.raster_traced_stamps()
    assert len(stamps) == 1, (what, len(stamps))
    # (A tip turning with the line starts a little on.)
    x, y = stamps[0][0], stamps[0][1]
    loops = [[(x + px * half, y + py * half) for px, py in loop] for loop in _oanim.brush_outline(way)]
    assert loops, what
    reach, painted = int(half * 1.5) + 3, 0
    for i in range(int(x) - reach, int(x) + reach + 1, 2):
        for j in range(int(y) - reach, int(y) + reach + 1, 2):
            at = (i + 0.5, j + 0.5)
            alpha = layer.raster_pixel(at[0] * ps, at[1] * ps)[3]
            painted += alpha > 0.5
            # The outline runs through cells a picture's 96th apart, blurred by one: a pixel and a half is its give here.
            # (Empty pixels only as far out as the brush's size: a turned picture's corners reach past it.)
            if (alpha > 0.5) != inside(loops, *at) and (alpha > 0.5 or math.dist(at, (x, y)) < half):
                assert away(loops, *at) < 1.5, (what, at, alpha, away(loops, *at))
    assert painted > 40, (what, painted)


checked("as drawn", name="Corner")
checked("turned", name="Corner", tipAngle=0.5)
checked("flipped across", name="Corner", flipXMode=1, tipAngle=0.5)
checked("flipped up and down, squashed", name="Corner", flipYMode=1, roundness=0.6, tipAngle=-1.1)
checked("wider than high", name="Wide", tipAngle=0.3)
checked("a ring's hole", name="Ring")
checked("a squashed round tip", name="Round (built-in)", roundness=0.4, tipAngle=0.7)
checked("following the line", way=0.9, name="Corner", shapeDynamics=1, align=1, tipAngle=0.4)
checked("not following it", way=0.9, name="Corner", tipAngle=0.4)

# --- What is a circle, and what is left out ---------------------------------------------------------------------------------
tool(**{**BASE, "name": "Round (built-in)"})
assert _oanim.brush_outline(0.3) == [], "a round brush: a circle"
tool(name="Corner", scattering=1, scatterMode=1)
assert _oanim.brush_outline(0.0) == [], "a spray's size is its circle's"
tool(**{**BASE, "name": "Specks"})
assert len(_oanim.brush_outline(0.0)) == 1, "the specks left out"
tool(name="Grain")
grain = _oanim.brush_outline(0.0)
assert len(grain) == 1 and all(0.75 < math.hypot(*p) < 1.05 for p in grain[0]), ("grain: one edge round it all", len(grain))
tool(name="Ring")
assert len(_oanim.brush_outline(0.0)) == 2, "a ring: its outside and its hole"

# --- The way the pen leans --------------------------------------------------------------------------------------------------
tool(name="Corner", drawFollowPen=1, drawPenAmount=1.0)
upright, leaning = _oanim.brush_outline(0.0), _oanim.brush_outline(0.0, 1.2)
turned = [(x * math.cos(1.2) - y * math.sin(1.2), x * math.sin(1.2) + y * math.cos(1.2)) for x, y in upright[0]]
assert max(math.dist(a, b) for a, b in zip(turned, leaning[0])) < 1e-4, "turned the way the pen leans"

# --- The way the mouse goes, smoothed --------------------------------------------------------------------------------------
for angle in (0.0, 1.0, 2.5, -2.0):
    path = [(400 + 6 * i * math.cos(angle), 300 - 6 * i * math.sin(angle)) for i in range(20)]
    # A pixel off it now and then hardly turns it.
    path = [(x + (i % 2) * 0.5, y) for i, (x, y) in enumerate(path)]
    got = _oanim.brush_cursor_way(path)
    assert abs(math.remainder(got - angle, 2 * math.pi)) < 0.1, (angle, got)
print("brush_outline: ok")
