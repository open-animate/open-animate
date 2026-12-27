"""How a Traced stamp covers pixels and how a stroke is put down (gpu/raster_traced.cc and gpu/brush_dynamics.hh, the
brush shader's twins in gpu/gpu_device_gl.cc): a hard Round stamp covers the pixels whose middles are inside it; Anti-
aliasing a ramp centred on the edge that widens with it; small stamps a steady thin line; a picture tip read sharp at
Anti-aliasing 0 and smoothly otherwise; the blend modes as W3C Compositing and Blending Level 1's formulas (and Porter-
Duff's for Erase and Behind); the grain's modes and Brightness and Contrast as their tooltips say; brush layers combined
by their modes' formulas; and old Anti-aliasing levels read as pixels.

The GPU's half (the brush shader's dabs against the CPU's picture of the same line) needs a window:
tests/test_traced_coverage_blend_window.py.

Run with:  OpenAnimate --background --python tests/test_traced_coverage_blend.py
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
Q = 1.0 / 255.0
BLEND = ("Normal", "Darken", "Multiply", "ColorBurn", "LinearBurn", "Subtract", "DarkerColor", "Lighten", "Screen",
         "ColorDodge", "GlowDodge", "Add", "AddGlow", "LighterColor", "Overlay", "SoftLight", "HardLight",
         "VividLight", "LinearLight", "PinLight", "HardMix", "Difference", "Exclusion", "Hue", "Saturation", "Color",
         "Brightness", "Divide", "Erase", "Behind", "ReplaceAlpha", "DarkBurn", "LightBurn", "CompareDensity",
         "EraseByCompare")
B = {name: i for i, name in enumerate(BLEND)}
GRAIN = {name: i for i, name in enumerate(("Normal", "Multiply", "Subtract", "Compare", "Outline", "Overlay",
                                           "ColorDodge", "ColorBurn", "HardMix", "Height"))}
DUAL = {name: i for i, name in enumerate(("Normal", "Multiply", "Add", "Subtract", "Darken", "Lighten", "Screen",
                                          "Overlay", "ColorDodge", "ColorBurn", "LinearBurn", "HardMix", "Height"))}


def close(a, b, tolerance=1e-4):
    return abs(a - b) < tolerance


def png_grey(width, height, value):
    rows = b"".join(b"\0" + bytes(value(x, y) for x in range(width)) for y in range(height))
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


library = pathlib.Path(tempfile.mkdtemp(prefix="oanim_coverage_"))
(library / "Brush Shapes").mkdir()
# A tip dark on its left half and white on its right: its edge down the middle (black covers, white doesn't).
(library / "Brush Shapes" / "Half.png").write_bytes(png_grey(16, 16, lambda x, y: 0 if x < 8 else 255))
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def fresh(width_px=20.0, color=(1.0, 0.0, 0.0, 1.0), **settings):
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=width_px * ps, line_color=color)
    base = {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "antiAliasPx": 1.0, "flow": 1.0, "jitter": 0.0,
            "roundness": 1.0, "rendering": 2, "blend": 0, "minWidthPx": 0.0, "taperOn": 0, "fadeOn": 0,
            "taperBySpeed": 0, "ribbon": 0, "scattering": 0, "shapeDynamics": 0, "colorDynamics": 0,
            "opacityJitter": 0, "grain": 0, "dual": ""}
    base.update(settings)
    for k, v in base.items():
        tool(k, v)
    return layer, ps


def stroke(points, ps):
    rows = ";".join("%r,%r,1.0,%r" % (x * ps, y * ps, 0.01 * i) for i, (x, y) in enumerate(points))
    assert ops.draw.stroke(samples=rows, pixel=ps) == {"FINISHED"}


def stamps():
    got, _ = _oanim.raster_traced_stamps()
    return [dict(zip(("x", "y", "rx", "ry"), s[:4])) for s in got]


def alpha(layer, ps, i, j):
    """The alpha of raster pixel (i, j), its middle at (i + 0.5, j + 0.5)."""
    return layer.raster_pixel((i + 0.5) * ps, (j + 0.5) * ps)[3]


def one_stamp(**settings):
    """One Round stamp 20 pixels across: the layer, its pixel size and the stamp."""
    layer, ps = fresh(spacing=5.0, **settings)
    stroke([(50.3, 0.2), (50.4, 0.2)], ps)
    s = stamps()
    assert len(s) == 1, len(s)
    return layer, ps, s[0]


# --- Hard: a pixel is covered where its middle is inside the stamp (point sampling), fully, and nowhere else --------
layer, ps, s = one_stamp(antiAliasPx=0.0)
inside = 0
for j in range(-13, 14):
    for i in range(36, 66):
        d = math.hypot(i + 0.5 - s["x"], j + 0.5 - s["y"])
        a = alpha(layer, ps, i, j)
        if abs(d - s["rx"]) < 1e-3:
            continue  # on the edge itself either way is fair
        want = 1.0 if d < s["rx"] else 0.0
        assert close(a, want, 1e-3), ("pixel-centre rule", i, j, d, a)
        inside += want > 0
assert abs(inside - math.pi * s["rx"] ** 2) < 2.0 * math.pi * s["rx"], inside

# --- Anti-aliasing: a ramp centred on the edge, half covered there, as wide as it is set -----------------------------
def ramp(px):
    """Coverage along the stamp's row out from its middle, and the pixels partly covered there."""
    layer, ps, s = one_stamp(antiAliasPx=px)
    j = math.floor(s["y"])
    out = []
    for i in range(math.floor(s["x"]), math.floor(s["x"]) + 18):
        out.append((math.hypot(i + 0.5 - s["x"], j + 0.5 - s["y"]), alpha(layer, ps, i, j)))
    return s, out


widths = {}
for px in (0.5, 1.0, 2.5, 4.0):
    s, row = ramp(px)
    for d, a in row:
        want = min(1.0, max(0.0, 0.5 - (d - s["rx"]) / px))
        assert close(a, round(want * 255) / 255, 1.01 * Q), (px, d, a, want)
    widths[px] = sum(1 for _, a in row if Q < a < 1.0 - Q)
assert widths[0.5] <= 1 and widths[0.5] < widths[2.5] < widths[4.0], widths
# Centred: the stamp lays as much in all at any softness (its area, within a pixel or so's rounding at its rim).
totals = []
for px in (0.0, 1.0, 4.0):
    layer, ps, s = one_stamp(antiAliasPx=px)
    totals.append(sum(alpha(layer, ps, i, j) for i in range(35, 67) for j in range(-16, 17)))
assert max(totals) - min(totals) < 0.02 * totals[0], totals
# A stamp narrower than its ramp: 2 pixels across under 2.5 and 5 pixels of Anti-aliasing. The ramp is held to its
# diameter, so its middle (laid on a pixel's middle here) still comes to full coverage; a 5 pixel ramp would leave it
# at 0.7 there, fainter the softer it was set.
for px in (2.5, 5.0):
    layer, ps = fresh(width_px=2.0, spacing=5.0, antiAliasPx=px)
    stroke([(50.5, 0.5), (50.6, 0.5)], ps)
    got = stamps()
    assert len(got) == 1 and close(got[0]["rx"], 1.0, 1e-3), got
    s = got[0]
    w = min(px, 2.0 * min(s["rx"], s["ry"]))
    for i in range(48, 54):
        d = math.hypot(i + 0.5 - s["x"], 0.5 - s["y"])
        want = min(1.0, max(0.0, 0.5 - (d - s["rx"]) / w))
        assert close(alpha(layer, ps, i, 0), round(want * 255) / 255, 1.01 * Q), ("small stamp's ramp", px, i, d,
                                                                                 alpha(layer, ps, i, 0), want)
    assert alpha(layer, ps, 50, 0) > 1.0 - Q, ("a small stamp's middle fully covered", px, alpha(layer, ps, 50, 0))

# --- Small stamps: a line under two pixels wide comes out steady, the same amount of paint along it ----------------
# Light Glaze (each pixel the strongest stamp's alone), so what is held is the stamps' coverage, not how a glaze builds
# a pixel up under many overlapping stamps; a hard line the same in any rendering (its stamps cover fully or not).
for width, aa, rendering in ((1.2, 1.0, 1), (0.6, 1.0, 1), (1.5, 2.5, 1), (3.0, 1.0, 1), (1.0, 0.0, 1), (1.0, 0.0, 2),
                             (1.6, 0.0, 2)):
    for spacing in (0.1, 0.25):
        layer, ps = fresh(width_px=width, antiAliasPx=aa, spacing=spacing, minWidthPx=0.0, rendering=rendering)
        stroke([(0.0, 0.37), (200.0, 7.37)], ps)
        sums = []
        for i in range(20, 180):
            y = 0.37 + 7.0 * (i + 0.5) / 200.0
            sums.append(sum(alpha(layer, ps, i, j) for j in range(math.floor(y) - 4, math.floor(y) + 5)))
        mean = sum(sums) / len(sums)
        assert close(mean, max(width, 1.0) if aa == 0.0 else width, 0.05 * width + 0.02) or aa == 0.0,             ("as much paint as the line is wide", width, aa, mean)
        if aa > 0.0:
            assert max(sums) - min(sums) < 0.1 * mean, ("steady thin line", width, aa, spacing, min(sums), max(sums))
        else:
            # Hard: every column has a pixel of it, and never more than the line's width rounded up.
            assert min(sums) >= 1.0 - Q and max(sums) <= math.ceil(width) + 1 + Q,                 ("steady hard line", width, spacing, rendering, min(sums), max(sums))

# --- A picture tip: read sharp (its own texels) at Anti-aliasing 0, by four taps a pixel otherwise -------------------
def picture_row(px, width_px):
    layer, ps = fresh(width_px=width_px, antiAliasPx=px, spacing=5.0, name="Half", color=(0.0, 0.0, 0.0, 1.0))
    stroke([(50.0, 0.0), (50.1, 0.0)], ps)
    s = stamps()[0]
    j = math.floor(s["y"])
    return [alpha(layer, ps, i, j) for i in range(math.floor(s["x"] - s["rx"]) + 1, math.floor(s["x"] + s["rx"]) - 1)]


sharp = picture_row(0.0, 64.0)
smooth = picture_row(1.0, 64.0)
# The tip's 16 texels shown 4 pixels each: sharp, every pixel covered or not; with Anti-aliasing, each pixel the mean
# of four taps half a pixel apart, so only a pixel the picture's edge runs through is between, by quarters.
assert all(a < Q or a > 1.0 - Q for a in sharp), sharp
between = [a for a in smooth if Q < a < 1.0 - Q]
assert len(between) <= 1 and all(min(abs(a - k / 4.0) for k in range(5)) < Q for a in smooth), smooth
assert all(a >= b - Q for a, b in zip(smooth, smooth[1:])), ("smooth goes one way across", smooth)
assert abs(sum(sharp) - sum(smooth)) < 1.5, (sum(sharp), sum(smooth))
# Softer from 2 px of Anti-aliasing: read from smaller copies, a halving sooner for each pixel more
# (brush_edge_tip_read); under that from the picture itself.
assert _oanim.brush_edge_tip_read(0.0) == 0.0 and _oanim.brush_edge_tip_read(1.9) == 0.0
assert close(_oanim.brush_edge_tip_read(2.5), 0.0) and close(_oanim.brush_edge_tip_read(3.5), 1.0)
# Shown larger than it is, the picture itself at any but the softest: the same.
softer = picture_row(3.5, 64.0)
assert all(abs(a - b) < Q for a, b in zip(softer, smooth)), (softer, smooth)

# --- The blend modes: W3C's formulas on sample colours ---------------------------------------------------------------
def lum(c):
    return 0.3 * c[0] + 0.59 * c[1] + 0.11 * c[2]


def clip_color(c):
    l, n, x = lum(c), min(c), max(c)
    if n < 0.0:
        c = [l + (k - l) * l / (l - n) for k in c]
    if x > 1.0:
        c = [l + (k - l) * (1 - l) / (x - l) for k in c]
    return c


def set_lum(c, l):
    d = l - lum(c)
    return clip_color([k + d for k in c])


def sat(c):
    return max(c) - min(c)


def set_sat(c, s):
    mx, mn = max(c), min(c)
    return [(k - mn) * s / (mx - mn) if mx > mn else 0.0 for k in c]


def soft_light(b, s):
    if s <= 0.5:
        return b - (1 - 2 * s) * b * (1 - b)
    d = ((16 * b - 12) * b + 4) * b if b <= 0.25 else math.sqrt(b)
    return b + (2 * s - 1) * (d - b)


def hard_light(b, s):
    return b * 2 * s if s <= 0.5 else 1 - 2 * (1 - b) * (1 - s)


SEPARABLE = {
    "Normal": lambda b, s: s,
    "Multiply": lambda b, s: b * s,
    "Screen": lambda b, s: b + s - b * s,
    "Overlay": lambda b, s: hard_light(s, b),
    "Darken": min,
    "Lighten": max,
    "ColorDodge": lambda b, s: 0.0 if b == 0 else 1.0 if s >= 1 else min(1.0, b / (1 - s)),
    "ColorBurn": lambda b, s: 1.0 if b == 1 else 0.0 if s <= 0 else 1 - min(1.0, (1 - b) / s),
    "HardLight": hard_light,
    "SoftLight": soft_light,
    "Difference": lambda b, s: abs(b - s),
    "Exclusion": lambda b, s: b + s - 2 * b * s,
}
NON_SEPARABLE = {
    "Hue": lambda b, s: set_lum(set_sat(s, sat(b)), lum(b)),
    "Saturation": lambda b, s: set_lum(set_sat(b, sat(s)), lum(b)),
    "Color": lambda b, s: set_lum(s, lum(b)),
    "Brightness": lambda b, s: set_lum(b, lum(s)),
}
COLOURS = [(0.9, 0.2, 0.1), (0.1, 0.5, 0.8), (0.5, 0.5, 0.5), (0.0, 0.0, 0.0), (1.0, 1.0, 1.0), (0.2, 0.9, 0.3),
           (0.75, 0.6, 0.15), (0.3, 0.05, 0.6)]
for name, f in SEPARABLE.items():
    for b in COLOURS:
        for s in COLOURS:
            got = _oanim.brush_blend_color(B[name], b, s)
            want = [f(b[k], s[k]) for k in range(3)]
            assert all(close(g, w, 1e-4) for g, w in zip(got, want)), (name, b, s, got, want)
for name, f in NON_SEPARABLE.items():
    for b in COLOURS:
        for s in COLOURS:
            got = _oanim.brush_blend_color(B[name], b, s)
            want = f(list(b), list(s))
            assert all(close(g, w, 1e-4) for g, w in zip(got, want)), (name, b, s, got, want)
# The ones W3C leaves out, by what they promise.
for b in COLOURS:
    for s in COLOURS:
        darker = _oanim.brush_blend_color(B["DarkerColor"], b, s)
        lighter = _oanim.brush_blend_color(B["LighterColor"], b, s)
        same = lambda c, d: all(close(x, y, 1e-6) for x, y in zip(c, d))
        assert (same(darker, b) or same(darker, s)) and lum(darker) <= min(lum(b), lum(s)) + 1e-6, (b, s, darker)
        assert (same(lighter, b) or same(lighter, s)) and lum(lighter) >= max(lum(b), lum(s)) - 1e-6, (b, s, lighter)
        # A layer's Glow Dodge: Color Dodge the other way round, the brush dodged by the base.
        glow = _oanim.brush_blend_color(B["GlowDodge"], b, s)
        dodge = _oanim.brush_blend_color(B["ColorDodge"], s, b)
        assert all(close(g, d, 1e-6) for g, d in zip(glow, dodge)), ("Glow Dodge: the brush dodged by the base", b, s)
        add = _oanim.brush_blend_color(B["Add"], b, s)
        add_glow = _oanim.brush_blend_color(B["AddGlow"], b, s)
        assert all(close(g, d, 1e-6) for g, d in zip(add_glow, add)), ("Add (Glow) takes Add's colour", b, s)
        hard = _oanim.brush_blend_color(B["HardMix"], b, s)
        assert all(h in (0.0, 1.0) for h in hard), ("Hard Mix solid or empty", hard)
        assert all(h == (1.0 if b[k] + s[k] >= 1.0 - 1e-5 else 0.0) for k, h in enumerate(hard)), (b, s, hard)
        divide = _oanim.brush_blend_color(B["Divide"], b, s)
        assert all(close(g, 1.0 if s[k] <= 0 else min(1.0, b[k] / s[k]), 1e-5) for k, g in enumerate(divide)), (b, s)
# Glow Dodge leaves black where the brush is black and lights a dark base by a light brush; Divide by black is white.
assert _oanim.brush_blend_color(B["GlowDodge"], (0.6, 0.6, 0.6), (0.0, 0.0, 0.0))[0] == 0.0, "black brush"
assert close(_oanim.brush_blend_color(B["GlowDodge"], (0.5, 0.5, 0.5), (0.25, 0.25, 0.25))[0], 0.5, 1e-6)
assert _oanim.brush_blend_color(B["Divide"], (0.0, 0.0, 0.0), (0.0, 0.0, 0.0))[0] == 1.0, "0 / 0 is white"


# brush_put_down, in 8-bit values: the darkening and mixing modes blend with the pixel as it shows over white paper and
# lay that over it by source-over; the lightening ones take the pixel's own colour toward the blend, its alpha kept.
def q8(v):
    return math.floor(min(max(v, 0.0), 1.0) * 255 + 0.5) / 255


for name in ("Normal", "Multiply", "Darken", "Difference", "Hue", "Color", "Screen", "Overlay", "ColorBurn", "Add"):
    keeps = name in ("Hue", "Color", "Screen", "Overlay", "ColorBurn", "Add")
    for cb, ab in (((0.2, 0.6, 0.9), 1.0), ((0.8, 0.3, 0.1), 0.5), ((0.0, 0.0, 0.0), 0.0)):
        for cover, opacity in ((1.0, 1.0), (0.5, 0.8), (1.0, 0.3)):
            cs = (0.9, 0.5, 0.2)
            px = [c * ab for c in cb] + [ab]
            got = _oanim.brush_put_down(B[name], cover, opacity, cs, px)
            a_s = q8(cover * opacity)
            cs = tuple(q8(c) for c in cs)  # the stroke comes as an 8-bit picture
            cb8 = [q8(c) for c in cb]  # the pixel read as 8-bit values too
            if keeps:
                mixed = _oanim.brush_blend_color(B[name], cb8, cs)
                want = [(cb8[k] + (min(1.0, mixed[k]) - cb8[k]) * a_s) * ab for k in range(3)] + [ab]
            else:
                white = [1 - q8(ab) * (1 - c) for c in cb8]
                mixed = _oanim.brush_blend_color(B[name], white, cs)
                want = [a_s * mixed[k] + (1 - a_s) * px[k] for k in range(3)] + [a_s + ab * (1 - a_s)]
            assert all(close(g, w, 1.01 * Q) for g, w in zip(got, want)), (name, cb, ab, cover, opacity, got, want)
            assert all(close(g * 255, round(g * 255), 1e-3) for g in got), ("8-bit", got)
# Over nothing Multiply and Darken paint as Normal does, Difference the colour's inverse (as over white), and the
# lightening modes lay nothing; Erase is destination-out, Behind destination-over.
normal = _oanim.brush_put_down(B["Normal"], 1.0, 1.0, (0.9, 0.5, 0.2), [0, 0, 0, 0])
for name in ("Multiply", "Darken"):
    assert _oanim.brush_put_down(B[name], 1.0, 1.0, (0.9, 0.5, 0.2), [0, 0, 0, 0]) == normal, name
got = _oanim.brush_put_down(B["Difference"], 1.0, 1.0, (0.9, 0.5, 0.2), [0, 0, 0, 0])
assert all(close(g, w, 1.01 * Q) for g, w in zip(got, (0.1, 0.5, 0.8, 1.0))), got
for name in ("Screen", "ColorBurn", "ColorDodge", "GlowDodge", "Add", "AddGlow", "Overlay", "DarkBurn", "LightBurn",
             "DarkerColor", "LighterColor", "VividLight", "LinearLight", "PinLight", "HardMix", "Hue", "Saturation",
             "Color", "Divide"):
    assert tuple(_oanim.brush_put_down(B[name], 1.0, 1.0, (0.9, 0.5, 0.2), [0, 0, 0, 0])) == (0.0, 0.0, 0.0, 0.0), name
# Dark Burn and Light Burn move the paint by a quarter of the opacity squared, whatever the brush's colour.
for name, way in (("DarkBurn", -1), ("LightBurn", 1)):
    for cs in ((0.2, 0.2, 0.2), (0.9, 0.1, 0.5)):
        for opacity in (1.0, 0.5):
            got = _oanim.brush_put_down(B[name], 1.0, opacity, cs, [0.6, 0.5, 0.4, 1.0])
            want = [c + way * 0.25 * q8(opacity) ** 2 for c in (0.6, 0.5, 0.4)] + [1.0]
            assert all(close(g, w, 1.01 * Q) for g, w in zip(got, want)), (name, cs, opacity, got, want)
# Glow Dodge and Add (Glow) at full opacity are Color Dodge and Add, and at half glow stronger than those do.
for glow, plain in (("GlowDodge", "ColorDodge"), ("AddGlow", "Add")):
    cs, px = (0.3, 0.6, 0.9), [0.5, 0.4, 0.6, 1.0]
    assert _oanim.brush_put_down(B[glow], 1.0, 1.0, cs, px) == _oanim.brush_put_down(B[plain], 1.0, 1.0, cs, px), glow
# (Add's differ only where it passes white, which Add reaches before it is faded.)
assert _oanim.brush_put_down(B["AddGlow"], 1.0, 0.5, (0.3, 0.6, 0.9), [0.5, 0.4, 0.6, 1.0])[2] == 1.0
assert _oanim.brush_put_down(B["Add"], 1.0, 0.5, (0.3, 0.6, 0.9), [0.5, 0.4, 0.6, 1.0])[2] < 0.85
# Over see-through paint Multiply darkens as over white: half-alpha red under a grey stroke.
got = _oanim.brush_put_down(B["Multiply"], 1.0, 1.0, (0.4, 0.4, 0.4), [0.5, 0.0, 0.0, 0.5])
assert got[3] == 1.0 and close(got[0], q8(0.4), 1.01 * Q) and close(got[1], q8(0.2), 1.01 * Q), got
under = [0.1, 0.3, 0.5, 0.5]
got = _oanim.brush_put_down(B["Erase"], 1.0, 0.6, (1, 1, 1), list(under))
assert all(close(g, q8(u * (1 - 0.6)), 1.01 * Q) for g, u in zip(got, under)), got
got = _oanim.brush_put_down(B["Behind"], 1.0, 1.0, (1.0, 0.0, 0.0), list(under))
assert close(got[3], 1.0, Q) and close(got[0], q8(0.1 + 0.5 * 1.0), 1.01 * Q) and close(got[1], 0.3, Q), got
got = _oanim.brush_put_down(B["Behind"], 1.0, 1.0, (1.0, 0.0, 0.0), [0.2, 0.4, 0.6, 1.0])
assert all(close(g, w, 0.51 * Q) for g, w in zip(got, (0.2, 0.4, 0.6, 1.0))), ("nothing shows under opaque paint", got)
# A fainter stroke behind (half its opacity here) adds to what is there, never takes its alpha down to its own: opaque
# paint stays opaque, half-alpha paint goes three quarters of the way (0.5 + 0.5 * 0.5).
got = _oanim.brush_put_down(B["Behind"], 1.0, 0.5, (1.0, 0.0, 0.0), [0.2, 0.4, 0.6, 1.0])
assert all(close(g, w, 0.51 * Q) for g, w in zip(got, (0.2, 0.4, 0.6, 1.0))), ("opaque stays opaque behind", got)
got = _oanim.brush_put_down(B["Behind"], 1.0, 0.5, (1.0, 0.0, 0.0), list(under))
assert close(got[3], 0.75, 1.01 * Q), ("a faint stroke behind half-alpha paint", got)
# Replace Alpha: as see-through as the line's opacity where it covers; Compare Density: the denser wins.
got = _oanim.brush_put_down(B["ReplaceAlpha"], 1.0, 0.4, (0.0, 1.0, 0.0), [0.5, 0.0, 0.0, 1.0])
assert close(got[3], q8(0.4), Q) and close(got[1], q8(0.4), 1.01 * Q) and got[0] < Q, got
# Half covered: the alpha and the straight colour each half the way.
got = _oanim.brush_put_down(B["ReplaceAlpha"], 0.5, 0.2, (0.0, 1.0, 0.0), [0.8, 0.0, 0.0, 0.8])
assert close(got[3], q8(0.5), 1.01 * Q) and close(got[0], q8(0.5 * 0.5), 1.01 * Q), got
assert close(got[1], q8(0.5 * 0.5), 1.01 * Q), got
got = _oanim.brush_put_down(B["CompareDensity"], 1.0, 0.4, (0, 1, 0), [0.5, 0, 0, 0.6])
assert all(close(g, w, 1e-6) for g, w in zip(got, (0.5, 0.0, 0.0, 0.6))), ("weaker: left alone", got)
got = _oanim.brush_put_down(B["CompareDensity"], 1.0, 0.8, (0, 1, 0), [0.5, 0, 0, 0.6])
assert close(got[3], q8(0.8), Q) and got[0] < Q, got
got = _oanim.brush_put_down(B["CompareDensity"], 1.0, 1.0, (0, 1, 0), [0.5, 0.2, 0, 1.0])
assert tuple(got) == (0.0, 1.0, 0.0, 1.0), ("as strong: the stroke wins", got)
# Erase by Compare: goes no further over a place at the same strength.
once = _oanim.brush_put_down(B["EraseByCompare"], 1.0, 0.5, (1, 1, 1), [0.9, 0.9, 0.9, 0.9])
assert close(once[3], 0.5, 1.01 * Q), once
again = _oanim.brush_put_down(B["EraseByCompare"], 1.0, 0.5, (1, 1, 1), list(once))
assert all(close(g, w, 1e-6) for g, w in zip(again, once)), (once, again)

# Every mode against strokes recorded from the reference (tests/data/blend_modes.json): two colours, one also at half
# opacity, over light, dark, strong and half see-through paint and over nothing, within 2 of 255.
recorded = json.loads((pathlib.Path(__file__).parent / "data" / "blend_modes.json").read_text(encoding="utf-8"))
assert len(recorded["modes"]) == 35, len(recorded["modes"])
for mode, places in recorded["modes"].items():
    for i, want in enumerate(places):
        (cs, opacity), (cb, ab) = recorded["over"][i // 5], recorded["under"][i % 5]
        px = [c / 255 * q8(ab) for c in cb] + [q8(ab)]
        got = _oanim.brush_put_down(int(mode), 1.0, opacity, [c / 255 for c in cs], px)
        assert abs(got[3] * 255 - want[3]) <= 2, ("alpha", mode, i, got, want)
        # (Straight colours, weighed by their alpha: a see-through one is only as exact as its bytes.)
        far = max(abs(got[k] * 255 - want[k] * got[3]) for k in range(3))
        assert far <= 2.0, (mode, i, far, got, want)

# Through the painter: a red stroke multiplied over a blue-grey fill comes out as the product.
layer, ps = fresh(width_px=20.0, color=(1.0, 0.5, 0.25, 1.0), blend=B["Multiply"], antiAliasPx=0.0)
_oanim.layer_raster_fill(layer.id, -200, -200, 200, 200, 0.4, 0.6, 0.8, 1.0)
stroke([(-50.0, 0.3), (50.0, 0.3)], ps)
r, g, b, a = layer.raster_pixel(0.5 * ps, 0.5 * ps)
assert close(r, q8(0.4), 1.01 * Q) and close(g, q8(0.3), 1.01 * Q) and close(b, q8(0.2), 1.01 * Q), (r, g, b)
assert layer.raster_pixel(0.5 * ps, 50.5 * ps)[:3] == (0.4, 0.6, 0.8) or \
    all(close(x, y, Q) for x, y in zip(layer.raster_pixel(0.5 * ps, 50.5 * ps)[:3], (0.4, 0.6, 0.8)))

# --- The grain's modes, as their tooltips say --------------------------------------------------------------------------
amount = _oanim.brush_grain_amount
ts = [i / 10 for i in range(11)]
# At depth 0 the paper takes nothing: Multiply, Subtract, Compare, Outline and Color Burn leave the amount, Normal raises
# it by half, Overlay, Color Dodge and Hard Mix as their formulas do with a white source, Height lays nothing.
for a in (0.0, 0.3, 0.7, 1.0):
    for t in ts:
        for name in ("Multiply", "Subtract", "Compare", "Outline", "ColorBurn"):
            assert close(amount(GRAIN[name], a, t, 0.0, 1.0, False, 0.5), a), ("depth 0 leaves it", name, a, t)
        assert close(amount(GRAIN["Normal"], a, t, 0.0, 1.0, False, 0.5), min(1.0, 1.5 * a))
        assert close(amount(GRAIN["HardMix"], a, t, 0.0, 1.0, False, 0.5), min(1.0, 2.0 * a))
        assert close(amount(GRAIN["Overlay"], a, t, 0.0, 1.0, False, 0.5), min(1.0, 2.0 * a) if a <= 0.5 else 1.0)
        assert amount(GRAIN["Height"], a, t, 0.0, 1.0, False, 0.5) == 0.0
for a in (0.2, 0.5, 0.9):
    for t in ts:
        mul = amount(GRAIN["Multiply"], a, t, 1.0, 1.0, False, 0.5)
        assert close(mul, a * (1 - t)), "Multiply: evenly"
        normal = amount(GRAIN["Normal"], a, t, 1.0, 1.0, False, 0.5)
        assert close(normal, min(1.0, a * (1.5 - t))), ("Normal: raised where light, taken where dark", a, t)
        sub = amount(GRAIN["Subtract"], a, t, 1.0, 1.0, False, 0.5)
        assert close(sub, max(0.0, a - t)), "Subtract: the dark parts subtracted"
        for flow in (0.2, 1.0):
            cmp = amount(GRAIN["Compare"], a * flow, t, 1.0, flow, False, 0.5)
            assert close(cmp, min(a * flow, 1 - t)), "Compare: no stronger than the paper lets"
        dodge = amount(GRAIN["ColorDodge"], a, t, 1.0, 1.0, False, 0.5)
        burn = amount(GRAIN["ColorBurn"], a, t, 1.0, 1.0, False, 0.5)
        assert dodge >= a - 1e-6 and burn <= a + 1e-6, (a, t, dodge, burn)
        assert close(dodge, 1.0 if t <= 0 else min(1.0, a / t)), ("Color Dodge: the amount by the paper", a, t)
        hard = amount(GRAIN["HardMix"], a, t, 1.0, 1.0, False, 0.5)
        assert close(hard, min(1.0, max(0.0, 2 * a - t))), ("Hard Mix: doubled less what the paper takes", a, t)
        outline = amount(GRAIN["Outline"], a, t, 1.0, 1.0, False, 0.5)
        assert close(outline, min(1.0, max(0.0, 2 * a - t))), ("Outline at full depth", a, t)
    # Color Dodge brighter where the grain is light, Color Burn deeper where it is dark.
    assert amount(GRAIN["ColorDodge"], a, 0.1, 1.0, 1.0, False, 0.5) >= amount(GRAIN["ColorDodge"], a, 0.9, 1, 1, 0, 0.5)
    assert amount(GRAIN["ColorBurn"], a, 0.9, 1.0, 1.0, False, 0.5) <= amount(GRAIN["ColorBurn"], a, 0.1, 1, 1, 0, 0.5)
    # Overlay: the paper's lightness overlaid, lighter where light, darker where dark.
    assert amount(GRAIN["Overlay"], a, 0.0, 1.0, 1.0, False, 0.5) >= a - 1e-6
    assert amount(GRAIN["Overlay"], a, 1.0, 1.0, 1.0, False, 0.5) <= a + 1e-6
    # Outline at half depth: the amount pushed away from the paper's height, kept where it equals it.
    assert close(amount(GRAIN["Outline"], a, a, 0.5, 1.0, False, 0.5), a)
    assert amount(GRAIN["Outline"], a, 1.0, 0.5, 1.0, False, 0.5) < a and \
        amount(GRAIN["Outline"], a, 0.0, 0.5, 1.0, False, 0.5) > a
# Solid paint stays solid in Overlay, Color Dodge and Color Burn, however dark the paper.
for name in ("Overlay", "ColorDodge", "ColorBurn"):
    for t in ts:
        assert amount(GRAIN[name], 1.0, t, 1.0, 1.0, False, 0.5) == 1.0, (name, t)
# Height: piling up where the paper stands high, more with every stamp, held to the stamp's flow.
h = [amount(GRAIN["Height"], 0.02 * n, 0.5, 1.0, 1.0, False, 0.5) for n in range(1, 6)]
assert h[0] < 0.05 and all(b >= a for a, b in zip(h, h[1:])) and h[4] - h[3] > 0.1, h
assert close(amount(GRAIN["Height"], 0.1, 0.5, 1.0, 1.0, False, 0.5), 0.5)
assert amount(GRAIN["Height"], 0.05, 0.9, 1.0, 1.0, False, 0.5) > amount(GRAIN["Height"], 0.05, 0.1, 1, 1, 0, 0.5)
assert close(amount(GRAIN["Height"], 0.5, 1.0, 1.0, 0.3, False, 0.5), 0.3), "no more than the stamp's flow"
# Boost Contrast: the grain's depths pushed away from its middle grey.
assert amount(GRAIN["Multiply"], 1.0, 0.7, 1.0, 1.0, True, 0.5) < amount(GRAIN["Multiply"], 1.0, 0.7, 1, 1, False, 0.5)
assert amount(GRAIN["Multiply"], 1.0, 0.3, 1.0, 1.0, True, 0.5) > amount(GRAIN["Multiply"], 1.0, 0.3, 1, 1, False, 0.5)
# Brightness and Contrast: a lighter grain takes less away, a contrastier one pushes its light and dark apart.
taken = _oanim.brush_grain_taken
for t in (0.2, 0.5, 0.8):
    assert close(taken(t, False, 0.0, 0.0), t) and close(taken(t, True, 0.0, 0.0), 1.0 - t)
    assert taken(t, False, 0.0, 0.5) < t < taken(t, False, 0.0, -0.5), t
assert taken(0.3, False, 0.6, 0.0) < 0.3 and taken(0.7, False, 0.6, 0.0) > 0.7
assert close(taken(0.5, False, 0.6, 0.0), 0.5)
assert taken(0.45, False, 1.0, 0.0) < 0.05 and taken(0.55, False, 1.0, 0.0) > 0.95, "all but a threshold at +100%"
assert close(taken(0.2, False, -1.0, 0.0), 0.5, 1e-3), "flat at -100%"
# Below 0 Contrast scales the paper in a straight line, 1 + c (the reference's at -70 kept 0.30 of its paper, at -40
# 0.60), not by tan((c + 1) pi / 4) (0.24 and 0.51).
assert close(taken(0.2, False, -0.7, 0.0), 0.41, 1e-3) and close(taken(0.2, False, -0.4, 0.0), 0.32, 1e-3), "1 + c"
# Brightness moves the lightness after Contrast, so even a flattened grain can be lifted clear or sunk whole.
assert close(taken(0.3, False, 0.0, 0.4), 0.1) and close(taken(0.3, False, 0.0, -0.4), 0.5)
assert close(taken(0.9, False, -1.0, -0.6), 0.8, 1e-3) and close(taken(0.1, False, -1.0, 0.6), 0.2, 1e-3)
# Above 0 by 1 / (1 - c), Brightness added before it and steepened with the grain.
assert close(taken(0.4, False, 0.5, 0.0), 0.3) and close(taken(0.45, False, 0.75, 0.0), 0.3, 1e-3), "1 / (1 - c)"
assert close(taken(0.5, False, 0.5, 0.2), 0.3) and close(taken(0.5, False, -0.5, 0.2), 0.4), "before a steeper one"
assert taken(0.2, False, -0.5, 1.0) == 0.0 and taken(0.8, False, -0.5, -1.0) == 1.0, "held to 0-1"

# --- Brush layers: each mode's formula on the coverages ----------------------------------------------------------------
def overlay(m, d):
    return 2 * m * d if m <= 0.5 else 1 - 2 * (1 - m) * (1 - d)


FORMULAS = {
    "Normal": lambda m, d: m + d - m * d,
    "Multiply": lambda m, d: m * d,
    "Add": lambda m, d: m + d,
    "Subtract": lambda m, d: m - d,
    "Darken": min,
    "Lighten": max,
    "Screen": lambda m, d: m + d - m * d,
    "Overlay": overlay,
    "ColorDodge": lambda m, d: 0.0 if m == 0 else 1.0 if d >= 1 else m / (1 - d),
    "ColorBurn": lambda m, d: 1.0 if m >= 1 else 0.0 if d <= 0 else 1 - (1 - m) / d,
    "LinearBurn": lambda m, d: m + d - 1,
    "HardMix": lambda m, d: 2 * m - (1 - d),
    "Height": lambda m, d: overlay(m, 1 - d),
}
for name, f in FORMULAS.items():
    for m in ts:
        for d in ts:
            want = min(1.0, max(0.0, f(m, d)))
            assert close(_oanim.brush_dual_combine(DUAL[name], m, d), want, 1e-5), (name, m, d, want)
# Multiply keeps paint only where both are.
assert _oanim.brush_dual_combine(DUAL["Multiply"], 1.0, 0.0) == 0.0 and _oanim.brush_dual_combine(DUAL["Multiply"], 0.0, 1.0) == 0.0


# 1 is the line's opacity: a layer's paint lifted past it by its own grain (up to `most`, full paint) counts whole, and
# the result stops at 1 but where the layer's paint is shown as it is.
MOST = 1.0 / 0.7
lifted = lambda name, m, d: _oanim.brush_dual_combine(DUAL[name], m, d, most=MOST)
assert close(lifted("Multiply", 0.5, 1.2), 0.6) and close(lifted("Multiply", 0.9, 1.4), 1.0)
assert close(lifted("Lighten", 0.5, 1.4), 1.4) and close(lifted("Lighten", 0.5, 9.0), MOST), "Lighten: as it is"
assert close(lifted("Normal", 0.0, 1.4), 1.4) and close(lifted("Normal", 0.01, 1.4), 1.0), "Normal: where nothing lies below"
assert close(lifted("Overlay", 0.4, 1.2), 0.96) and close(lifted("ColorBurn", 0.5, 1.25), 0.6)
assert close(lifted("LinearBurn", 0.5, 1.3), 0.8) and close(lifted("HardMix", 0.3, 1.2), 0.8)
assert close(lifted("ColorDodge", 0.0, 1.2), 1.0) and close(lifted("ColorDodge", 0.0, 1.0), 0.0)
assert close(lifted("Darken", 0.5, 1.4), 0.5) and close(lifted("Subtract", 0.9, 1.4), 0.0)
# So does the paint of the layers below, lifted by theirs.
assert close(lifted("Multiply", 1.4, 0.5), 0.7) and close(lifted("LinearBurn", 1.4, 0.5), 0.9)
assert close(lifted("Subtract", 1.4, 0.2), 1.2) and close(lifted("Lighten", 1.4, 0.5), 1.4)
assert close(lifted("Normal", 1.4, 0.0), 1.4) and close(lifted("Normal", 1.4, 0.2), 1.0)
assert close(lifted("Height", 0.4, 1.4), 0.0) and close(lifted("Height", 0.8, 1.4), lifted("Height", 0.8, 1.0)), "Height"


# Through the painter: a brush layer's Opacity is how far its combination goes.
def with_layer(mode, opacity):
    layer, ps = fresh(width_px=20.0, antiAliasPx=0.0, color=(0.0, 0.0, 0.0, 1.0))
    tip = {"name": "Round (built-in)", "drawSize": 10.0 * ps, "spacing": 0.1, "falloff": 0, "antiAliasPx": 0.0,
           "flow": 1.0, "rendering": 2, "jitter": 0.0, "dynamics": "{}", "dualMode": mode, "layerAffects": 0,
           "layerOpacity": opacity}
    tool("dual", json.dumps(tip))
    stroke([(-60.0, 0.2), (60.0, 0.2)], ps)
    return alpha(layer, ps, 0, 7), alpha(layer, ps, 0, 0)


edge, middle = with_layer(DUAL["Multiply"], 1.0)
assert edge < Q and close(middle, 1.0, Q), ("Multiply: only where both lay", edge, middle)
edge, middle = with_layer(DUAL["Multiply"], 0.5)
assert close(edge, q8(0.5), 1.01 * Q) and close(middle, 1.0, Q), ("half the way at 50%", edge)
edge, middle = with_layer(DUAL["Multiply"], 0.0)
assert close(edge, 1.0, Q), ("0% leaves the layers below", edge)

# --- Old Anti-aliasing levels read as pixels ------------------------------------------------------------------------
levels = [_oanim.brush_edge_from_level(n) for n in range(-1, 6)]
assert levels[0] == 0.0 and levels[1] == 0.0, levels
# Weak is softer than a pixel's plain area sampling (old brushes drew their edges half a pixel wider than their level).
assert 1.0 < levels[2] < 2.0, levels
assert all(b >= a for a, b in zip(levels, levels[1:])) and max(levels) <= 5.0, levels
assert all(abs((levels[k + 1] - levels[k]) - 1.0) < 1e-6 for k in (2, 3, 4)), ("a pixel more each level", levels)

print("test_traced_coverage_blend: OK")
