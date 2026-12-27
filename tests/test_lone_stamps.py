"""Single stamps with Edge Inside (make_stamp, stamp_cover and what they call in gpu/raster_traced.cc), pixel by pixel
against the rules worked out again here: a squashed hard tip, thin or not, a soft tip's place and least sizes, a picture's least
sizes, a picture turned or flipped without Anti-aliasing laid a row at a time, opacities in whole 255ths, Thickness of
one side, what random sizes make of stamps and of a spray's particles, the least step and the flow by the narrower side.

The GPU's half needs a window: tests/test_tip_taps_window.py.

Run with:  OpenAnimate --background --python tests/test_lone_stamps.py
"""

import json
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


library = pathlib.Path(tempfile.mkdtemp(prefix="oanim_lone_stamps_"))
(library / "Brush Shapes").mkdir()
CORNER = lambda x, y: x < 53 or (y < 40 and x < 80)
(library / "Brush Shapes" / "Corner.png").write_bytes(png_grey(100, 100, lambda x, y: 0 if CORNER(x, y) else 255))
(library / "Brush Shapes" / "Wide.png").write_bytes(png_grey(80, 40, lambda x, y: 0))
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


NAMES = ("x", "y", "rx", "ry", "angle", "cap", "amount", "r", "g", "b", "depth", "image", "flips")


def stroke(points, width_px, pressure=1.0, **settings):
    """A stroke through `points` (pixels) on a fresh raster layer: the layer, its pixel's size and the stamps laid."""
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=width_px * ps, line_color=(0.0, 0.0, 0.0, 1.0))
    base = {"dynamics": "{}", "spacing": 5.0, "falloff": 0, "antiAliasPx": 1.5, "flow": 1.0, "jitter": 0.0,
            "roundness": 1.0, "rendering": 2, "blend": 0, "minWidthPx": 0.0, "taperOn": 0, "fadeOn": 0,
            "taperBySpeed": 0, "ribbon": 0, "scattering": 0, "shapeDynamics": 0, "colorDynamics": 0, "tipAngle": 0.0,
            "opacityJitter": 0, "grain": 0, "dual": "", "flipXMode": 0, "flipYMode": 0, "stabilizeWindow": 0,
            "edgeInside": 1, "thicknessOneSide": 0, "flowBySpacing": 0}
    base.update(settings)
    for k, v in base.items():
        tool(k, v)
    rows = ["%r,%r,%r,%r" % (x * ps, y * ps, pressure, 0.01 * i) for i, (x, y) in enumerate(points)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
    got, _seed = _oanim.raster_traced_stamps()
    return layer, ps, [dict(zip(NAMES, s)) for s in got]


def lone(width_px, x=60.3, y=0.7, **settings):
    layer, ps, got = stroke([(x, y), (x + 0.01, y)], width_px, **settings)
    assert len(got) == 1, len(got)
    return layer, ps, got[0]


def pixels(layer, ps, s, reach=None):
    """{(i, j): alpha} of the pixels round a stamp, `j` upward."""
    r = reach or int(max(s["rx"], s["ry"]) + 4)
    i0, j0 = math.floor(s["x"]), math.floor(s["y"])
    return {(i, j): layer.raster_pixel((i + 0.5) * ps, (j + 0.5) * ps)[3]
            for i in range(i0 - r, i0 + r + 1) for j in range(j0 - r, j0 + r + 1)}


def same(got, want, within, what):
    miss = max(((abs(a - want(i, j)), (i, j), a, want(i, j)) for (i, j), a in got.items()))
    assert miss[0] <= within, (what, miss)
    assert max(got.values()) > 0.2, (what, "it draws")


def clamp(v, lo=0.0, hi=1.0):
    return min(max(v, lo), hi)


# --- Squashed thin: each row's share of the rectangle, times the ramp along ------------------------------------------------
def thin_cover(s, edge):
    ca, sa = math.cos(s["angle"]), math.sin(s["angle"])
    wide, narrow = max(s["rx"], s["ry"]), min(s["rx"], s["ry"])
    ends = 0.8 * wide if wide < 4.0 else wide - 0.8
    ramp = max(ends - 0.75, 0.05) if wide < 4.0 else min(narrow, edge, wide - 3.0) + 1.5

    def at(i, j):
        """By steps along the pixel's middle row: how many of them lie in the rectangle."""
        dy, inside, steps = j + 0.5 - s["y"], 0, 400
        for k in range(steps):
            dx = i + (k + 0.5) / steps - s["x"]
            inside += abs(dx * ca + dy * sa) < ends and abs(-dx * sa + dy * ca) < narrow - 0.5
        left = (i - s["x"]) * ca + dy * sa
        return inside / steps * clamp((ends - abs(left)) / ramp)
    return at


for width, aa in ((14.0, 1.5), (14.0, 3.5), (6.0, 2.5)):
    for angle in (0.0, 0.35, 1.2, math.pi / 2, 2.6):
        layer, ps, s = lone(width, antiAliasPx=aa, roundness=0.15, tipAngle=angle)
        assert abs(s["rx"] - 0.5 * width) < 1e-3 and abs(s["ry"] - max(0.075 * width, 1.0)) < 1e-3, s
        same(pixels(layer, ps, s), thin_cover(s, aa), 0.012, ("squashed thin", width, aa, angle))
print("thin stamps checked")


# --- Squashed, not thin: by the canvas's rows, between the stamp's ellipse and one the Anti-aliasing smaller ----------------
def rows_cover(s, edge):
    ca, sa, rx, ry = math.cos(s["angle"]), math.sin(s["angle"]), s["rx"], s["ry"]

    def inside(x, y, ax, ay):
        return ((x * ca + y * sa) / ax) ** 2 + ((-x * sa + y * ca) / ay) ** 2 < 1.0

    def crossing(y, ax, ay):
        """Where the row `y` enters and leaves the ellipse, by halving from its middle there; None where it misses."""
        middle = -y * ca * sa * (ax ** -2 - ay ** -2) / ((ca / ax) ** 2 + (sa / ay) ** 2)
        if not inside(middle, y, ax, ay):
            return None
        out = []
        for way in (-1.0, 1.0):
            near, far = 0.0, 2.0 * max(ax, ay)
            for _ in range(40):
                half = 0.5 * (near + far)
                near, far = (half, far) if inside(middle + way * half, y, ax, ay) else (near, half)
            out.append(middle + way * near)
        return out

    top = max(rx * abs(math.sin(k / 2000.0 * math.pi) * sa) + ry * abs(math.cos(k / 2000.0 * math.pi) * ca)
              for k in range(1001))

    def at(i, j):
        x, y = i + 0.5 - s["x"], j + 0.5 - s["y"]
        own = crossing(y, rx, ry)
        if own is None:
            return 0.0
        left = x <= 0.5 * (own[0] + own[1])
        far_in = x - own[0] if left else own[1] - x
        less = crossing(y, rx - edge, ry - edge) if min(rx, ry) > edge else None
        if less:
            if less[0] < x < less[1]:
                return 1.0
            return clamp(far_in / ((less[0] - own[0] if left else own[1] - less[1]) + 1.0))
        row = top - abs(y) + (0.5 if y > 0.0 else -0.5)
        return clamp(far_in / (0.5 * (own[1] - own[0]) + (0.5 if left else 1.5))) * clamp(row / edge)
    return at


for width, roundness, aa in ((40.0, 0.2, 3.5), (40.0, 0.7, 2.5), (14.0, 0.75, 3.5), (60.0, 0.18, 1.5)):
    for angle in (0.0, 0.35, 1.2, math.pi / 2, 2.6):
        layer, ps, s = lone(width, antiAliasPx=aa, roundness=roundness, tipAngle=angle)
        same(pixels(layer, ps, s), rows_cover(s, aa), 0.012, ("squashed", width, roundness, aa, angle))
# Upright and thinner than twice the Anti-aliasing reaches, no pixel of it is full (the reference's are 199 of 255 at the
# most, 8 pixels thick).
layer, ps, s = lone(40.0, x=60.0, antiAliasPx=3.5, roundness=0.19, tipAngle=math.pi / 2)
assert max(pixels(layer, ps, s).values()) < 0.8, max(pixels(layer, ps, s).values())
print("squashed stamps checked")

# --- A soft tip without Anti-aliasing: its falloff at each pixel's upper left corner -----------------------------------------
SOFT = 1
layer, ps, s = lone(14.0, antiAliasPx=0.0, falloff=SOFT)
same(pixels(layer, ps, s), lambda i, j: (lambda q: _oanim.brush_falloff_at(SOFT, q) if q < 1.0 else 0.0)(
    math.hypot(i - s["x"], j + 1.0 - s["y"]) / s["rx"]), 0.02, "a soft tip's corner")

# --- The least sizes: a soft tip's grow with how soft it is, a picture's keep its proportions -------------------------------
half_at = next(t / 1000.0 for t in range(1001) if _oanim.brush_falloff_at(SOFT, t / 1000.0) <= 0.5)
reach = 1.5 - 0.5 * clamp((half_at - 0.35) / 0.65)
assert 1.0 < reach <= 1.5, reach
_, _, s = lone(0.8, falloff=SOFT)
assert abs(s["rx"] - reach) < 2e-3 and abs(s["amount"] - 0.4 / reach) < 2e-3, ("a soft stamp under its least", s, reach)
_, _, s = lone(12.0, falloff=SOFT, roundness=0.02)
assert abs(s["ry"] - reach) < 2e-3, ("a soft stamp's least thickness", s, reach)
_, _, s = lone(0.8)
assert abs(s["rx"] - 1.0) < 1e-3 and abs(s["amount"] - 0.4) < 1e-3, ("a hard one's", s)
_, _, s = lone(12.0, name="Wide", roundness=0.02)
assert abs(s["rx"] - 6.0) < 1e-3 and abs(s["ry"] - 0.5) < 1e-3, ("a flat picture's least thickness by its shape", s)
for roundness in (1.0, 0.3):
    _, _, s = lone(1.0, name="Wide", roundness=roundness)
    assert abs(s["rx"] - 1.0) < 1e-3 and abs(s["ry"] - 0.5) < 1e-3 and abs(s["amount"] - 0.5) < 1e-3, (
        "a tiny picture by its longer side", roundness, s)
print("least sizes checked")


# --- Without Anti-aliasing, turned or flipped: a row at a time ----------------------------------------------------------------
def by_rows(s):
    ca, sa = math.cos(s["angle"]), math.sin(s["angle"])

    def at(i, j):
        dy = j + 0.5 - (s["y"] - 0.5)
        inside = [k / 64.0 for k in range(-64 * 40, 64 * 40)
                  if abs(k / 64.0 * ca + dy * sa) < s["rx"] and abs(-k / 64.0 * sa + dy * ca) < s["ry"]]
        if not inside:
            return 0.0
        left = s["x"] + inside[0]
        dx = left + (i - math.floor(left)) + 0.5 - s["x"]
        u, v = dx * ca + dy * sa, -dx * sa + dy * ca
        if abs(u) >= s["rx"] or abs(v) >= s["ry"]:
            return 0.0
        u, v = (-u if int(s["flips"]) & 1 else u), (-v if int(s["flips"]) & 2 else v)
        return float(CORNER(50.0 + 50.0 * u / s["rx"], 50.0 - 50.0 * v / s["ry"]))
    return at


for settings in ({"tipAngle": 0.4}, {"tipAngle": 1.9}, {"tipAngle": math.pi}, {"flipXMode": 1}, {"flipYMode": 1},
                 {"tipAngle": 4.0, "flipXMode": 1}):
    layer, ps, s = lone(18.0, name="Corner", antiAliasPx=0.0, **settings)
    got, want = pixels(layer, ps, s), by_rows(s)
    off = [(p, a) for p, a in got.items() if abs(a - want(*p)) > 0.01]
    # The rows' ends are found here in 64ths of a pixel: a pixel or two may fall the other way.
    assert len(off) <= 3 and sum(got.values()) > 100.0, (settings, len(off), off[:4])
# Laid as it is, neither: each pixel by its own middle.
layer, ps, s = lone(18.0, name="Corner", antiAliasPx=0.0, y=0.62)
same(pixels(layer, ps, s), lambda i, j: (lambda u, v: float(abs(u) < 9.0 and abs(v) < 9.0 and CORNER(
    50.0 + 50.0 * u / 9.0, 50.0 - 50.0 * v / 9.0)))(i + 0.5 - s["x"], j + 0.5 - s["y"]), 0.01, "a picture as it is")
print("rows checked")

# --- Opacities in whole 255ths, cut down -----------------------------------------------------------------------------------
fade = json.dumps({"opacity": {"pressure": {"min": 0.0, "max": 1.0}}})
for pressure in (0.03, 0.12, 0.25, 0.5):
    _, _, s = lone(10.0, pressure=pressure, dynamics=fade)
    whole = s["cap"] * 255.0
    assert abs(whole - round(whole)) < 1e-3 and 0.0 <= 255.0 * pressure - whole < 1.0, (pressure, whole)
    _, _, s = lone(10.0, pressure=pressure, dynamics=fade, edgeInside=0)
    assert abs(s["cap"] - pressure) < 1e-3, ("as set without Edge Inside", pressure, s["cap"])

# --- Thickness of one side: the height only, both ways -------------------------------------------------------------------------
for roundness, one, across, up in ((1.5, 1, 10.0, 15.0), (0.5, 1, 10.0, 5.0), (1.5, 0, 15.0, 10.0), (0.5, 0, 10.0, 5.0)):
    _, _, s = lone(20.0, roundness=roundness, thicknessOneSide=one)
    assert abs(s["rx"] - across) < 1e-3 and abs(s["ry"] - up) < 1e-3, (roundness, one, s)
print("opacities and thickness checked")

# --- Random sizes under two pixels: a line's stamps are held and fade, a spray's particles shrink ------------------------------
random_size = {"random": {"min": 0.2, "max": 1.0}}
ACROSS = [(x, 0.5) for x in range(0, 121, 3)]
_, _, got = stroke(ACROSS, 2.0, dynamics=json.dumps({"size": random_size}), spacing=1.0)
assert len(got) > 20 and all(abs(s["rx"] - 1.0) < 1e-3 for s in got), "held at a pixel's radius"
assert min(s["amount"] for s in got) < 0.5 and max(s["amount"] for s in got) > 0.8, "and fading"
_, ps, _ = stroke(ACROSS, 2.0)
spray = {"scattering": 1, "scatterMode": 1, "particleUnit": 0, "count": 4, "spacing": 0.5}
_, _, got = stroke(ACROSS, 20.0, dynamics=json.dumps({"particleSize": random_size}), particleSize=2.0 * ps, **spray)
assert min(s["rx"] for s in got) < 0.4 and max(s["rx"] for s in got) > 0.8, "particles smaller than a pixel"
assert all(s["amount"] > 0.999 for s in got), "at their whole strength"
# However small they are set.
_, _, got = stroke(ACROSS, 20.0, particleSize=0.02 * ps, **spray)
assert got and all(abs(s["amount"] - 0.01) < 1e-3 for s in got), ("a fiftieth of a pixel wide", got[:1])

# --- The least step and the flow of close stamps ------------------------------------------------------------------------------
STEADY = [(x, 0.5) for x in range(0, 121, 3)]


def step_of(width, **settings):
    _, _, got = stroke(STEADY, width, spacing=0.01, **settings)
    return (got[-1]["x"] - got[0]["x"]) / (len(got) - 1)


for width, roundness, want in ((8.0, 1.0, 1.0), (1.0, 0.45, 1.0), (3.0, 0.45, 2.0 / 3.0), (8.0, 0.45, 0.5), (8.0, 0.6, 0.6)):
    assert abs(step_of(width, roundness=roundness) - want) < 0.01, (width, roundness, step_of(width, roundness=roundness))
# A stamp under two pixels wide is drawn as one two wide but spaced by its own width, the least step a pixel.
for width, spacing, want in ((0.5, 1.5, 1.0), (1.0, 0.8, 1.0), (1.0, 1.5, 1.5), (1.5, 0.8, 1.2), (1.5, 1.5, 2.25), (2.0, 1.5, 3.0)):
    _, _, got = stroke(STEADY, width, spacing=spacing)
    step = (got[-1]["x"] - got[0]["x"]) / (len(got) - 1)
    assert abs(step - want) < 0.01 and abs(got[3]["rx"] - 1.0) < 1e-3, (width, spacing, step, got[3]["rx"])
# A tip turning with the line lays its first stamp a quarter of its size on, or a step on where that is less; so does a
# spray whose particles face along the line, by the particles' size. One that doesn't turn starts where the line does.
turning = dict(shapeDynamics=1, align=1)
for width, spacing, first in ((40.0, 0.3, 10.0), (40.0, 1.0, 10.0), (20.0, 1.5, 5.0), (40.0, 0.15, 6.0)):
    for how, want in ((turning, first), ({}, 0.0)):
        _, _, got = stroke(STEADY, width, spacing=spacing, **how)
        assert abs(got[0]["x"] - want) < 0.02, (width, spacing, how, got[0]["x"])
        assert abs(got[1]["x"] - got[0]["x"] - width * spacing) < 0.05, ("then its own spacing", width, spacing, got[:2])
# A random thickness shortens each stamp's own spacing, not the least.
squashed = json.dumps({"thickness": {"random": {"min": 0.2, "max": 1.0}}})
assert abs(step_of(8.0, dynamics=squashed) - 1.0) < 0.01, step_of(8.0, dynamics=squashed)
for roundness in (1.0, 0.7, 0.45):
    _, _, got = stroke(STEADY, 30.0, spacing=0.05, roundness=roundness, flowBySpacing=1)
    assert abs(got[5]["amount"] - 3.0 * 0.05 / roundness) < 2e-3, (roundness, got[5]["amount"])
# A flow its inputs take past full is thinned from there, and is full at most: 2.5 times full, 0.15 of it, and of 0.6.
strong = json.dumps({"flow": {"pressure": {"min": 2.5, "max": 2.5}}})
for spacing, want in ((0.05, 0.375), (0.2, 1.0)):
    _, _, got = stroke(STEADY, 30.0, spacing=spacing, dynamics=strong, flowBySpacing=1)
    assert abs(got[5]["amount"] - want) < 2e-3, (spacing, got[5]["amount"])
_, _, got = stroke(STEADY, 30.0, spacing=0.05, dynamics=strong)
assert got[5]["amount"] == 1.0, got[5]["amount"]

# --- An input can take a setting up to 10 times ----------------------------------------------------------------------
for most, want in ((5.0, 50.0), (10.0, 100.0), (12.0, 100.0)):
    _, _, got = stroke(STEADY, 20.0, dynamics=json.dumps({"size": {"pressure": {"min": most, "max": most}}}))
    assert abs(got[0]["rx"] - want) < 0.02, (most, got[0]["rx"])

# --- A strip of random sizes: a width of its own at each slice, 4 pixels apart, along one copy of its picture --------------------
strip = dict(name="Wide", ribbon=1, spacing=0.05)
_, _, got = stroke(STEADY, 20.0, dynamics=json.dumps({"size": random_size}), **strip)
assert len(got) >= 28 and len({round(s["rx"], 3) for s in got}) > 0.8 * len(got), ("a width a slice", len(got))
_, _, got = stroke(STEADY, 20.0, **strip)
assert len({round(s["rx"], 3) for s in got}) == 1, "one width without"
print("test_lone_stamps: OK")
