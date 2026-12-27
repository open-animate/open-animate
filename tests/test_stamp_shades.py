"""Stamps of different brightness in one line. A random colour change spreads evenly over what the colour has room for
(ColorPart in gpu/raster_traced.cc): black changed by up to 20% either way comes out evenly 0 to 20% bright, with no
pile of stamps left black. A stamp's colour lies over those before it by its amount and opacity's share of the coverage
there (paint_stamp), also on a covered pixel and where the stamp is fainter than what is there. The white end of a tip
screened with the line's colour takes the brightness change where it acts on the sub colour (TracedStamp::white). In a
window, a vector line drawn by the GPU against the same one painted on the CPU.

Run with:  OpenAnimate --background --python tests/test_stamp_shades.py
"""

import math
import pathlib
import struct
import tempfile
import zlib

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
EITHER = '{"value": {"random": {"min": -1.0, "max": 1.0}}}'
DOWN = '{"value": {"random": {"min": -1.0, "max": -1.0}}}'


def png_rgba(width, height, pixel):
    rows = b"".join(b"\0" + b"".join(bytes(pixel(x, y)) for x in range(width)) for y in range(height))
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


# A picture with a white left half and a black right half.
library = pathlib.Path(tempfile.mkdtemp(prefix="oanim_stamp_shades_"))
(library / "Brush Shapes").mkdir()
(library / "Brush Shapes" / "Halves.png").write_bytes(
    png_rgba(64, 64, lambda x, y: (255, 255, 255, 255) if x < 32 else (0, 0, 0, 255)))
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}

PLAIN = {"stabilizeWindow": 0, "dynamics": "{}", "spacing": 0.3, "falloff": 0, "antiAliasPx": 0.0, "flow": 1.0,
         "jitter": 0.0, "roundness": 1.0, "rendering": 2, "blend": 0, "taperOn": 0, "fadeOn": 0, "scattering": 0,
         "shapeDynamics": 0, "colorDynamics": 1, "hueDrift": 0.0, "satDrift": 0.0, "valDrift": 1.0, "colorTarget": 0,
         "tipAngle": 0.0, "grain": 0}


def painted(color, pressures=(1.0, 1.0), width=40.0, length=600.0, **settings):
    """A straight line of stamps on a fresh raster layer: a reader of its pixels, and its stamps."""
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=width * ps, line_color=color + (1.0,))
    for k, v in dict(PLAIN, **settings).items():
        assert ops.brush.setting_set(setting=k, value=str(v), target="TOOL") == {"FINISHED"}, k
    a, b = pressures
    rows = ["%r,%r,%r,%r" % ((i * length / 60.0 - length / 2.0) * ps, 0.0, a + (b - a) * i / 60.0, i * 0.02)
            for i in range(61)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps, live="0") == {"FINISHED"}
    return (lambda x: layer.raster_pixel((x + 0.5) * ps, 0.5 * ps)), _oanim.raster_traced_stamps()[0]


# A random change spreads over the room there is, whichever end the colour is at.
for name, color, low, high in (("black", 0.0, 0.0, 0.2), ("dark grey", 0.1, 0.0, 0.3), ("white", 1.0, 0.8, 1.0),
                               ("grey", 0.5, 0.3, 0.7)):
    _, stamps = painted((color,) * 3, width=8.0, valDrift=0.2, dynamics=EITHER)
    shades = sorted(s[7] for s in stamps)
    n, room = len(shades), high - low
    assert n > 150, n
    assert low - 1e-4 <= shades[0] < low + 0.05 * room and high - 0.05 * room < shades[-1] <= high + 1e-4, (name, shades)
    for share in (0.25, 0.5, 0.75):
        assert abs(shades[int(share * n)] - (low + share * room)) < 0.14 * room, (name, share, shades[int(share * n)])
    assert len(set(round(s, 6) for s in shades)) > 0.95 * n, (name, "no pile at the end")
print("random changes spread over the room they have")


def laid(stamps, x):
    """What the stamps lay at the pixel `x` of the line's middle row, each over those before it: (colour, coverage), or
    None with a stamp's edge too near to tell."""
    c = a = 0.0
    for s in stamps:
        d = abs(x + 0.5 - s[0]) - math.sqrt(max(s[2] ** 2 - (0.5 - s[1]) ** 2, 0.0))
        if abs(d) < 0.8:
            return None
        if d > 0.0:
            continue
        cap, amount = s[5], s[6]
        a = max(a, a + (cap - a) * amount)
        c += (s[7] - c) * min(amount * cap / a, 1.0) if a > 0.0 else 0.0
    return c, a


OPACITY = '{"opacity": {"pressure": {"min": 0.0, "max": 1.0}}, "value": {"random": {"min": -1.0, "max": 1.0}}}'
for what, pressures, settings in (("full stamps", (1.0, 1.0), {}), ("half flow", (1.0, 1.0), {"flow": 0.5}),
                                  ("fading", (1.0, 0.2), {"dynamics": OPACITY}),
                                  ("fading, half flow", (1.0, 0.2), {"dynamics": OPACITY, "flow": 0.5}),
                                  ("growing", (0.2, 1.0), {"dynamics": OPACITY, "flow": 0.5})):
    pixel, stamps = painted((0.5,) * 3, pressures, **{"dynamics": EITHER, **settings})
    seen, differs = 0, 0
    for x in range(-270, 270):
        want = laid(stamps, x)
        if want is None or want[1] <= 0.0:
            continue
        # (The layer's pixels are premultiplied.)
        got = pixel(x)
        assert abs(got[3] - want[1]) < 0.01 and abs(got[0] - want[0] * want[1]) < 0.012, (what, x, got, want)
        seen += 1
        differs += abs(want[0] - 0.5) > 0.05
    assert seen > 200 and differs > 100, (what, seen, differs)
print("later stamps lie over earlier ones")

# The white end of a screened tip: moved with the sub colour, the black end with the main one.
TIP = {"name": "Halves", "tipImageMode": 2, "tipColor": 3, "spacing": 5.0, "valDrift": 0.3, "dynamics": DOWN}
for target, white, black in ((0, 1.0, 0.2), (1, 0.7, 0.5), (2, 0.7, 0.2)):
    pixel, stamps = painted((0.5,) * 3, width=60.0, length=1.0, colorTarget=target, **TIP)
    x = int(stamps[0][0])
    got = pixel(x - 15), pixel(x + 15)
    assert abs(got[0][0] - white) < 0.01 and abs(got[1][0] - black) < 0.01, (target, got)
print("the white end changes with the sub colour")


# In a window: the GPU's line as the CPU's, its colours too, however its fainter stamps are laid.
W, H = 320, 64


def shown(pressures, **settings):
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    vps = 2.0 / doc.height
    ops.layer.new()
    ops.draw.preset_load(name="Ink")
    wm.set_draw(line_width=40.0 * vps, line_color=(0.5, 0.5, 0.5, 1.0))
    for k, v in dict(PLAIN, antiAliasPx=1.0, **settings).items():
        assert ops.brush.setting_set(setting=k, value=str(v), target="TOOL") == {"FINISHED"}, k
    a, b = pressures
    rows = ["%r,%r,%r,%r" % ((-129.629 + i * 260.0 / 40.0) * vps, (-5.083 + 0.3 * i) * vps, a + (b - a) * i / 40.0, i * 0.02)
            for i in range(41)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=vps, live="0") == {"FINISHED"}
    art = oanim.data.layers.active
    got = _oanim.render_kept(W, H, 1.0 / vps, 0.0, 0.0, fresh=True)
    if got is None:
        return None
    _oanim.traced_line_pictures(art.id, every=True, fresh=True)
    cpu = _oanim.traced_line_pictures_image(-W // 2, -H // 2, W, H)
    return got[0], cpu


for ordered in (True, False):
    was = _oanim.glaze_ordered()[0]
    _oanim.glaze_ordered(ordered)
    try:
        for what, pressures, settings in (("steady", (1.0, 1.0), {"dynamics": EITHER, "flow": 0.5}),
                                          ("fading", (1.0, 0.2), {"dynamics": OPACITY, "flow": 0.5}),
                                          ("fading, full flow", (1.0, 0.2), {"dynamics": OPACITY}),
                                          ("white end", (1.0, 1.0), dict(TIP, spacing=0.3, colorTarget=2))):
            both = shown(pressures, **settings)
            if both is None:
                continue
            gpu, cpu = both
            off = covered = 0
            shades = set()
            for r in range(H):
                for i in range(W):
                    g, c = (r * W + i) * 4, ((H - 1 - r) * W + i) * 4
                    # Its solid part (an edge's straight colour is rounded from few levels).
                    if min(gpu[g + 3], cpu[c + 3]) < 40:
                        continue
                    covered += 1
                    shades.add(cpu[c] // 8)
                    off += abs(gpu[g] - cpu[c]) > 4 or abs(gpu[g + 3] - cpu[c + 3]) > 3
            print("  %s, %s: %d of %d pixels off, %d shades" % (what, "in one draw" if ordered else "one by one", off,
                                                             covered, len(shades)))
            assert covered > 5000 and len(shades) > 2 and off < 0.02 * covered, (what, ordered, off, covered, shades)
    finally:
        _oanim.glaze_ordered(was)
print("test_stamp_shades: OK")
