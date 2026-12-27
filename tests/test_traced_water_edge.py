"""The water edge on raster layers (gpu/raster_traced.cc): a Traced stroke's rim adds paint, most at the edge and evenly
less to nothing past Rim Width (a share of the line's radius, or pixels with Rim Unit Pixels), its brightness less by
Rim Darkness; Rim Blur softens it and spreads it past the stroke; Soft Pool pools the paint just inside the line's edge,
where it is more than round it; When Lifted, only once the pen lifts. Painting as it is drawn comes out as painting at once.

Run with:  OpenAnimate --background --python tests/test_traced_water_edge.py
"""

import math

import oanim

wm, ops = oanim.wm, oanim.ops
Q = 1.0 / 255.0


def close(a, b, tolerance=1e-4):
    return abs(a - b) <= tolerance


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def fresh(edge=True, size=0.4, opacity=0.1, darkness=0.0, blur=0.0, on_lift=False, color=(1.0, 0.0, 0.0, 0.5),
          smooth=False, strength=1.0, vivid=0.0, aa=0, falloff=0):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=20.0 * ps, line_color=color)
    for k, v in {"dynamics": "{}", "spacing": 0.1, "falloff": falloff, "antiAliasPx": {0: 0.0, 1: 1.5, 2: 2.5}[aa], "flow": 1.0, "jitter": 0.0,
                 "roundness": 1.0, "rendering": 2, "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0,
                 "stabilizeWindow": 0, "rasterMode": 0, "waterEdge": int(edge), "waterEdgePixels": 0, "waterEdgeSize": size,
                 "waterEdgeOpacity": opacity, "waterEdgeDarkness": darkness, "waterEdgeBlur": blur,
                 "waterEdgeOnLift": int(on_lift), "waterEdgeSmooth": int(smooth), "waterEdgeStrength": strength,
                 "waterEdgeVividness": vivid}.items():
        tool(k, v)
    return layer, ps


def stroke(points, ps, live=False):
    rows = ["%r,%r,1.0,%r" % (x * ps, y * ps, 0.012 * i) for i, (x, y) in enumerate(points)]
    return ops.draw.stroke(samples=";".join(rows), pixel=ps, live="1" if live else "0")


def pixel(layer, ps, x, y):
    return layer.raster_pixel((x + 0.5) * ps, (y + 0.5) * ps)


LINE = [(50.5, 0.5), (250.5, 0.5)]
# The line's stamps (radius 10, hard edged) fill rows -9 to 9; rows 10 and -10 are empty. Rim Width 0.4 of the radius
# reaches 4 pixels in from the edge, so row 0 is well inside it.
ROWS = range(-12, 13)


def column(layer, ps, x=150):
    return [pixel(layer, ps, x, y) for y in ROWS]


def at(rows, y):
    return rows[y - ROWS[0]]


def jump(rows):
    """The largest change in alpha from one row to the next."""
    return max(abs(a[3] - b[3]) for a, b in zip(rows, rows[1:]))


def saturation(p):
    hi, lo = max(p[:3]), min(p[:3])
    return (hi - lo) / hi if hi > 0.0 else 0.0


# --- Without it the line is flat ----------------------------------------------------------------------------------------
layer, ps = fresh(edge=False)
stroke(LINE, ps)
for y in (0, 6, 8, 9):
    assert close(pixel(layer, ps, 150, y)[3], 0.5, Q), (y, pixel(layer, ps, 150, y))
assert pixel(layer, ps, 150, 10)[3] == 0.0

# --- The rim: more opaque than the middle, strongest at the edge ------------------------------------------------------
layer, ps = fresh()
stroke(LINE, ps)
for x in (150, 151, 157):
    middle = pixel(layer, ps, x, 0)
    assert close(middle[3], 0.5, Q), ("the middle, past the rim, as it was", x, middle)
    for y in (9, -9):
        rim = pixel(layer, ps, x, y)
        assert rim[3] > middle[3] + Q, ("the rim gathers paint", x, y, rim, middle)
        # Red, as it was (no darkness).
        assert close(rim[0], rim[3], 1e-3) and rim[1] == 0.0, rim
    assert pixel(layer, ps, x, 9)[3] >= pixel(layer, ps, x, 6)[3] - Q, ("strongest at the edge", x)
assert pixel(layer, ps, 150, 10)[3] == 0.0, "no blur: nothing past the line"
sharp = column(layer, ps)

# --- How much: 9 x Rim Opacity x (Rim Width + 1 - d) / Rim Width of coverage, d pixels from the outside, a third of it on
# the outermost row, added to the line's own ----------------------------------------------------------------------------
layer, ps = fresh(opacity=0.05, size=0.8)
stroke(LINE, ps)
for y in range(1, 10):
    d = 10 - y
    want = min(0.5 + 0.45 * max(9 - d, 0) / 8 * (1 / 3 if d == 1 else 1), 1.0)
    for row in (y, -y):
        assert close(pixel(layer, ps, 150, row)[3], want, 1.5 * Q), (row, pixel(layer, ps, 150, row), want)

# --- Rim Opacity and Rim Width: more opacity gathers more; a wider rim reaches further in -----------------------------
layer, ps = fresh(opacity=0.05)
stroke(LINE, ps)
little = pixel(layer, ps, 150, 9)[3]
layer, ps = fresh(opacity=0.3)
stroke(LINE, ps)
assert pixel(layer, ps, 150, 9)[3] > little + Q, ("more paint gathers", little)
layer, ps = fresh(size=0.2)
stroke(LINE, ps)
assert close(pixel(layer, ps, 150, 4)[3], 0.5, Q), "a 2 pixel rim doesn't reach row 4, 6 pixels in"
layer, ps = fresh(size=0.8)
stroke(LINE, ps)
assert pixel(layer, ps, 150, 4)[3] > 0.5 + Q, "an 8 pixel rim does"

# --- Switched off: its settings kept but not painted, the line flat; Color Mixing's switch (wetPaint) is another's -------
layer, ps = fresh()
tool("waterEdge", 0)
stroke(LINE, ps)
for y in (0, 6, 8, 9):
    assert close(pixel(layer, ps, 150, y)[3], 0.5, Q), ("Watercolor Edge off", y, pixel(layer, ps, 150, y))
edges = []
for mixing in (0, 1):
    layer, ps = fresh()
    tool("rasterMode", 0)
    tool("wetPaint", mixing)
    stroke(LINE, ps)
    edges.append([pixel(layer, ps, 150, y) for y in range(-12, 13)])
assert edges[0] == edges[1] and edges[0][12 + 9][3] > 0.5 + Q, ("the edge goes by its own switch", edges)

# --- Rim Darkness: the rim darker, the middle as it was ---------------------------------------------------------------
layer, ps = fresh(darkness=0.5)
stroke(LINE, ps)
for y in (9, -9):
    got = pixel(layer, ps, 150, y)
    assert got[0] / got[3] < 1.0 - 2 * Q and got[1] <= Q, ("darker", y, got)
assert close(pixel(layer, ps, 150, 0)[0], 0.5, Q), "inside, no edge, no darkening"
dark = column(layer, ps)

# The rim's colour is the line's, its brightness 200/255 less at 100%, by the rim's share of all the paint there: a solid
# line's rim darkens though it can't get more opaque.
layer, ps = fresh(darkness=1.0, opacity=0.6, size=0.8, color=(0.9, 0.3, 0.6, 1.0))
stroke(LINE, ps)
for y in (8, 6, 4, -7):
    rim = 5.4 * (9 - (10 - abs(y))) / 8
    keep = 1.0 - rim / (1.0 + rim) * (200 / 255) / 0.9
    got = pixel(layer, ps, 150, y)
    assert close(got[3], 1.0, Q) and all(close(g, c * keep, 2 * Q) for g, c in zip(got, (0.9, 0.3, 0.6))), (y, got, keep)

# --- Rim Blur: softer, spreading past the line in its darkened colour ------------------------------------------------
layer, ps = fresh(darkness=0.5, blur=0.2)
stroke(LINE, ps)
got = pixel(layer, ps, 150, 10)
assert got[3] > 0.0, ("it spreads past the line", got)
assert got[0] / got[3] < 1.0 - 2 * Q and got[1] <= Q, ("in its darkened colour", got)
assert jump(column(layer, ps)) < jump(dark), "softer"
assert pixel(layer, ps, 150, 30)[3] == 0.0, "a blur of 2 pixels doesn't reach 20 past the edge"

# --- When Lifted: the edge is there at the end -----------------------------------------------------------------------
layer, ps = fresh(on_lift=True)
stroke(LINE, ps)
assert pixel(layer, ps, 150, 9)[3] > pixel(layer, ps, 150, 0)[3] + Q

# --- Soft Pool: the paint pools just inside the line's edge ----------------------------------------------------------
# What a pixel holds over the mean of the square Rim Width round it, 1.245 x Pool Strength x (1 + the colour's
# brightness) of it added: on a hard edge, a share of that square's rows past the line.
layer, ps = fresh(edge=False)
stroke(LINE, ps)
flat = column(layer, ps)
layer, ps = fresh(smooth=True, size=0.3, strength=0.8, color=(0.6, 0.6, 0.6, 0.5))
stroke(LINE, ps)
got = column(layer, ps)
for y in ROWS:
    past = max(abs(y) + 3 - 9, 0) if abs(y) <= 9 else None
    want = 0.0 if past is None else 0.5 + 1.245 * 0.8 * 1.6 * 0.5 * past / 7
    assert close(at(got, y)[3], min(want, 1.0), 1.5 * Q), (y, at(got, y), want)
# Black gains the less by its brightness: half of white's.
gains = []
for grey in (0.0, 1.0):
    layer, ps = fresh(smooth=True, size=0.3, strength=0.4, color=(grey, grey, grey, 0.4))
    stroke(LINE, ps)
    gains.append(at(column(layer, ps), 8)[3] - 0.4)
assert close(gains[1], 2 * gains[0], 3 * Q) and gains[0] > 0.02, gains
layer, ps = fresh(smooth=True, size=0.3, strength=0.8, aa=1)
stroke(LINE, ps)
pooled = column(layer, ps)
assert at(pooled, 9)[3] > at(flat, 9)[3] + Q, "it pools"
assert close(at(pooled, 0)[3], 0.5, Q) and at(pooled, 12)[3] == 0.0, "the middle as it was, nothing past the line"
# Pool Strength: more pools more.
layer, ps = fresh(smooth=True, size=0.3, strength=0.2, aa=1)
stroke(LINE, ps)
assert at(column(layer, ps), 9)[3] < at(pooled, 9)[3] - Q, "less strength, less pooled"
# Not the Crisp Rim.
layer, ps = fresh(size=0.3, aa=1)
stroke(LINE, ps)
assert column(layer, ps) != pooled, "Soft Pool differs from Crisp Rim"
# Pool Vividness: the pools brighter, not darker.
looks = []
for vivid in (0.0, 0.9):
    layer, ps = fresh(smooth=True, size=0.3, strength=0.8, vivid=vivid, aa=1, color=(1.0, 0.6, 0.5, 0.5))
    stroke(LINE, ps)
    looks.append(pixel(layer, ps, 150, 9))
assert max(looks[1][:3]) / looks[1][3] > max(looks[0][:3]) / looks[0][3] + 0.01, looks

# --- Live: painting sample by sample comes out as painting at once -------------------------------------------------
path = [(10.0 + 4.0 * i, 30.0 * math.sin(i * 0.15)) for i in range(50)]
for kw in ({}, {"blur": 0.3, "darkness": 0.4}, {"on_lift": True},
           {"smooth": True, "size": 0.3, "strength": 0.7, "vivid": 0.6, "aa": 2, "falloff": 1}):
    results = []
    for live in (False, True, None):
        layer, ps = fresh(**kw) if live is not None else fresh(**dict(kw, edge=False))
        stroke(path, ps, live=bool(live))
        results.append([pixel(layer, ps, x, y) for x in range(0, 220, 2) for y in range(-45, 45, 2)])
    assert results[0] != results[2], ("the edge shows", kw)
    assert results[0] == results[1], ("live and at once differ", kw)

# --- Split into tiles another way: the same --------------------------------------------------------------------------
# Moved half a tile (128 pixels) each way, the line falls across other tiles' edges (256 pixels apart): pixel for pixel
# the same edge, as it reads the stroke across tiles and works in whole numbers where a sum's start would show.
for kw in ({"blur": 0.3, "darkness": 0.4, "opacity": 0.3}, {"smooth": True, "size": 0.3, "strength": 0.7, "vivid": 0.6,
                                                           "aa": 2, "falloff": 1}):
    looks = []
    for dx, dy in ((0, 0), (128, 128)):
        layer, ps = fresh(**kw)
        stroke([(x + dx, y + dy) for x, y in path], ps)
        looks.append([pixel(layer, ps, x + dx, y + dy) for x in range(0, 220, 2) for y in range(-45, 45, 2)])
    assert looks[0] == looks[1], ("tiles split otherwise", kw)

# --- Rim Unit Pixels: the rim and blur a number of pixels whatever the line's width ------------------------------------
def edge_rows(width_px, **pixels):
    layer, ps = fresh(blur=0.2)
    wm.set_draw(line_width=width_px * ps)
    for k, v in pixels.items():
        tool(k, v)
    stroke(LINE, ps)
    return [pixel(layer, ps, 150, y)[3] for y in range(-30, 31)]


# At a 20 pixel line 0.4 of the radius is 4 pixels and 0.2 is 2: the same rim as 4 and 2 pixels.
as_share = edge_rows(20.0)
as_pixels = edge_rows(20.0, waterEdgePixels=1, waterEdgeSizePx=4.0, waterEdgeBlurPx=2.0)
assert as_share == as_pixels, "4 pixels is 0.4 of a 10 pixel radius"
# Twice as wide: the share's rim grows to 8 pixels, the pixels' stays 4, a 4 pixel rim on a 40 pixel line.
wide_share = edge_rows(40.0)
wide_pixels = edge_rows(40.0, waterEdgePixels=1, waterEdgeSizePx=4.0, waterEdgeBlurPx=2.0)
assert wide_share != wide_pixels, "a share grows with the line, pixels don't"
# The 4 pixel rim's alpha inside the wider line: the edge's rows as on the narrow line, shifted out by 10 pixels.
narrow_in = [a for a in as_pixels[30 + 4:30 + 10]]
wide_in = [a for a in wide_pixels[30 + 14:30 + 20]]
assert narrow_in == wide_in, (narrow_in, wide_in)
assert wide_share[30 + 13] != wide_pixels[30 + 13], "the share's 8 pixel rim reaches further in"

print("test_traced_water_edge: all passed")
