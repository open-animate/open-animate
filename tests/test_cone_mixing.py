"""Mixing in cone space: with Mix Colors In Pigment (`mix_space` Cone) the Sub Colour and Raster Layers' Smudge and
Blend mix colours as the eye's cones see them (brush_dynamics.hh's brush_mix, in an LMS cone space), unlike mixing
them as stored (Standard, RGB). Pigment Light (`mix_light`) takes the
colours toward light before they mix: brighter mixes (by luminance, CIE Y). The Traced engine (the only one).

Run with:  OpenAnimate --background --python tests/test_cone_mixing.py
"""

import oanim

wm, ops = oanim.wm, oanim.ops
RED = (1.0, 0.0, 0.0, 1.0)
GREEN = (0.0, 1.0, 0.0, 1.0)
ORANGE = (0.9, 0.6, 0.1, 1.0)
BLUE = (0.0, 0.2, 1.0, 1.0)
YELLOW = (0.95, 0.85, 0.05, 1.0)
ALONG = [(-200.0 + 5.0 * i, 0.0) for i in range(81)]


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def fresh():
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    return oanim.data.layers.active, 2.0 / doc.height


def line(ps, color, points, sub=RED, **extra):
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    wm.set_draw(line_width=20.0 * ps, line_color=color, sub_color=sub)
    base = {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "antiAliasPx": 0.0, "flow": 1.0, "rendering": 0,
            "mergedAlpha": 0, "grain": 0, "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0, "drawPressure": 0,
            "drawOpacityPressure": 0, "stabilizeWindow": 0, "rasterMode": 0, "rasterStrength": 0.5,
            "rasterWetness": 0.3, "rasterPull": 0.7, "rasterPressure": 0.0, "rasterAllLayers": 0, "waterEdge": 0,
            "dual": "", "subColor": 0.0, "mixSpace": 0, "mixLight": 0.0}
    base.update(extra)
    for k, v in base.items():
        tool(k, v)
    rows = ["%r,%r,1.0,%r" % (x * ps, y * ps, 0.012 * i) for i, (x, y) in enumerate(points)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}


def straight(p):
    return [c / p[3] for c in p[:3]] if p[3] > 0 else [0.0, 0.0, 0.0]


def middle(layer, ps):
    return [straight(layer.raster_pixel((x + 0.5) * ps, 0.5 * ps)) for x in range(-150, 150, 10)]


def near(a, b, tol):
    return max(abs(x - y) for x, y in zip(a, b)) < tol


def luminance(c):
    """Relative luminance (CIE Y) of a straight sRGB colour: how bright it looks."""
    lin = [v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4 for v in c]
    return 0.2126 * lin[0] + 0.7152 * lin[1] + 0.0722 * lin[2]


def greenness(c):
    return c[1] - 0.5 * (c[0] + c[2])


# --- The Sub Colour ------------------------------------------------------------------------------------------------
def sub_mixed(color=RED, sub=GREEN, share=0.5, **extra):
    layer, ps = fresh()
    line(ps, color, ALONG, sub=sub, subColor=share, **extra)
    return middle(layer, ps)


# Standard: red and green half and half, the mean of the colours as stored; Pigment Light changes nothing there.
rgb = sub_mixed()
assert all(near(p, (0.5, 0.5, 0.0), 0.01) for p in rgb), rgb[0]
assert all(near(p, rgb[0], 0.01) for p in sub_mixed(mixLight=1.0)), "Pigment Light is for Pigment only"
# Pigment: every stamp alike, every channel in range, at any light.
for t in (0.0, 0.5, 1.0):
    got = sub_mixed(mixSpace=1, mixLight=t)
    assert all(near(p, got[0], 0.01) for p in got), (t, got[0])
    assert all(0.0 <= c <= 1.0 for c in got[0]), (t, got[0])
# A colour mixed with itself stays itself.
same = sub_mixed(color=ORANGE, sub=ORANGE, mixSpace=1, mixLight=0.5)
assert all(near(p, ORANGE[:3], 0.02) for p in same), same[0]
# Blue and yellow: mixed otherwise as the cones mix them than as stored.
plain = sub_mixed(color=BLUE, sub=YELLOW)[0]
cone = sub_mixed(color=BLUE, sub=YELLOW, mixSpace=1, mixLight=0.5)[0]
assert not near(cone, plain, 0.01), (cone, plain)
# Pure blue and yellow half and half: a grey as stored, greener as the cones mix them, as paints do.
plain = sub_mixed(color=(0.0, 0.0, 1.0, 1.0), sub=(1.0, 1.0, 0.0, 1.0))[0]
cone = sub_mixed(color=(0.0, 0.0, 1.0, 1.0), sub=(1.0, 1.0, 0.0, 1.0), mixSpace=1, mixLight=0.0)[0]
assert near(plain, (0.5, 0.5, 0.5), 0.01), plain
assert greenness(cone) > greenness(plain) + 0.05, (cone, plain)
# Black and white: a darker grey than as stored, as paints mix.
grey = sub_mixed(color=(0.0, 0.0, 0.0, 1.0), sub=(1.0, 1.0, 1.0, 1.0), mixSpace=1, mixLight=0.0)[0]
assert near(grey, (grey[0],) * 3, 0.01) and grey[0] < 0.5 - 0.05, grey
# Pigment Light: brighter mixes (by luminance), step by step.
looks = [luminance(sub_mixed(mixSpace=1, mixLight=t)[0]) for t in (0.0, 0.5, 1.0)]
assert looks[0] < looks[1] < looks[2] and looks[2] > looks[0] + 0.03, looks
looks = [luminance(sub_mixed(color=BLUE, sub=YELLOW, mixSpace=1, mixLight=t)[0]) for t in (0.0, 1.0)]
assert looks[1] > looks[0] + 0.03, looks


# --- Smudge and Blend: one dab of blue on the orange line ----------------------------------------------------------
def dab(mode, **extra):
    layer, ps = fresh()
    line(ps, ORANGE, ALONG)
    settings = dict(rasterMode=mode, rasterStrength=0.6, rasterWetness=0.0, rasterPull=0.0, rasterBlur=0.2)
    settings.update(extra)
    line(ps, BLUE, [(0.0, 0.0), (0.3, 0.0)], **settings)
    return [straight(layer.raster_pixel((x + 0.5) * ps, (y + 0.5) * ps)) for x in (-1, 0) for y in (-1, 0)]


for mode in (1, 2):
    got = dab(mode)
    # Between its own blue and the orange it took up, as stored.
    for p in got:
        assert all(min(b, o) - 0.02 <= c <= max(b, o) + 0.02 for c, b, o in zip(p, BLUE, ORANGE)), (mode, p)
    assert not near(got[0], BLUE[:3], 0.05) and not near(got[0], ORANGE[:3], 0.05), (mode, got[0])
    # More Color Pickup lays more of the orange (orange's red is 0.9, the blue's none).
    assert dab(mode, rasterStrength=0.9)[0][0] > got[0][0] + 0.02, mode
    # Pigment: another mix; with more light, a brighter one.
    dim = dab(mode, mixSpace=1, mixLight=0.0)
    bright = dab(mode, mixSpace=1, mixLight=1.0)
    assert not near(bright[0], got[0], 0.01), (mode, bright[0], got[0])
    assert luminance(bright[0]) > luminance(dim[0]), (mode, bright[0], dim[0])

# --- What Pigment mixes to: fitted to the reference -------------------------------------------------------------------
# The stored colours through Pigment Light's curve, their cone responses averaged at BRUSH_PIGMENT_POWER, fitted to
# the reference's pairs of colours mixed from one to the other: black and white half and half come out nearly black
# (stored RGB gives 0.5), blue and yellow a dark green-blue with no red left, and red into white an orange-red, where
# mixing in linear light gave a greyish pink.
BLACK, WHITE = (0.0, 0.0, 0.0, 1.0), (1.0, 1.0, 1.0, 1.0)
grey = sub_mixed(color=BLACK, sub=WHITE, mixSpace=1)
assert all(near(p, (0.055, 0.055, 0.055), 0.01) for p in grey), grey[0]
teal = sub_mixed(color=(0.0, 0.0, 1.0, 1.0), sub=(1.0, 1.0, 0.0, 1.0), mixSpace=1)
assert all(near(p, (0.0, 0.373, 0.361), 0.01) for p in teal), teal[0]
orange = sub_mixed(color=RED, sub=WHITE, mixSpace=1)
assert all(near(p, (1.0, 0.285, 0.142), 0.01) for p in orange), orange[0]
# Pigment Light 10% and 20%, measured too: the reference's grey 0.106 and 0.161.
for light, want in ((0.1, 0.106), (0.2, 0.161)):
    grey = sub_mixed(color=BLACK, sub=WHITE, mixSpace=1, mixLight=light)
    assert all(near(p, (want,) * 3, 0.015) for p in grey), (light, grey[0])
# Nearly black, on the curve's straight foot: at 40% it is sRGB's own, by which greys 0.01 and 0.02 half and half with
# white come out 0.298 and 0.318 (without the foot 0.271 and 0.278).
for dark, want in ((0.01, 0.298), (0.02, 0.318)):
    grey = sub_mixed(color=(dark, dark, dark, 1.0), sub=WHITE, mixSpace=1, mixLight=0.4)
    assert all(near(p, (want,) * 3, 0.012) for p in grey), (dark, grey[0])

print("test_cone_mixing: all passed")
