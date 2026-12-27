"""Line Hue, Saturation and Brightness Shift and Line Layer Color: each line starts from a colour changed at random, one
number for the whole line, and its stamps' own changes come on top of it. Every brush layer starts from the same.

Run with:  OpenAnimate --background --python tests/test_line_color_changes.py
"""

import colorsys
import json
import os
import tempfile

import oanim

wm, ops = oanim.wm, oanim.ops
_oanim = oanim._oanim
root = tempfile.mkdtemp(prefix="oanim_line_color_")
COLOR = (0.8, 0.4, 0.2, 1.0)
H, S, V = colorsys.rgb_to_hsv(*COLOR[:3])
PLAIN = {"dynamics": "{}", "spacing": 1.2, "falloff": 0, "antiAliasPx": 0.0, "flow": 1.0, "rendering": 0,
         "mergedAlpha": 0, "grain": 0, "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0, "stabilizeWindow": 0,
         "rasterMode": 0, "dual": "", "subColor": 0.0, "colorDynamics": 1, "layerColorOn": 0, "colorPerLine": 0,
         "colorTarget": 0, "hueDrift": 0.0, "satDrift": 0.0, "valDrift": 0.0, "lineHueDrift": 0.0, "lineSatDrift": 0.0,
         "lineValDrift": 0.0, "lineLayerColor": 0.0}


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def lines(n, raster=True, dots=8, **extra):
    """`n` lines of separate round stamps, one under another: each line's stamps' colours."""
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    assert (ops.layer.new_raster() if raster else ops.layer.new()) == {"FINISHED"}
    layer, ps = oanim.data.layers.active, 2.0 / doc.height
    ops.draw.preset_load(name="Ink")
    wm.set_draw(line_width=20.0 * ps, line_color=COLOR)
    for k, v in {**PLAIN, **extra}.items():
        tool(k, v)
    out = []
    for i in range(n):
        y = 0.5 + 30.0 * (i - n // 2)
        rows = ["%r,%r,1.0,%r" % (x * ps, y * ps, 0.012 * k) for k, x in enumerate(range(0, 24 * dots, 4))]
        assert ops.draw.stroke(samples=";".join(rows), pixel=ps, live="0") == {"FINISHED"}
    if raster:
        for i in range(n):
            y = 0.5 + 30.0 * (i - n // 2)
            got = [layer.raster_pixel((24.0 * k + 0.5) * ps, y * ps) for k in range(dots - 1)]
            assert all(p[3] > 0.99 for p in got), got
            out.append([tuple(c / p[3] for c in p[:3]) for p in got])
    return layer, out


def spread(values):
    return max(values) - min(values)


def turn(a, b):
    return (a - b + 0.5) % 1.0 - 0.5


# With every one at 0 the line is the drawing colour.
_, got = lines(3)
assert all(max(abs(a - b) for a, b in zip(c, COLOR)) < 0.012 for line in got for c in line), got

# A line's change is one for all its stamps, goes either way, and stays within the amount.
for setting, part, amount, most in (("lineHueDrift", 0, 0.5, 0.25), ("lineSatDrift", 1, 0.2, 0.2),
                                    ("lineValDrift", 2, 0.15, 0.15)):
    _, got = lines(16, **{setting: amount})
    moved = []
    for line in got:
        hsv = [colorsys.rgb_to_hsv(*c) for c in line]
        assert spread([h[2] for h in hsv]) < 0.01 and spread([h[1] for h in hsv]) < 0.02, (setting, hsv)
        moved.append(turn(hsv[0][0], H) if part == 0 else hsv[0][part] - (S, V)[part - 1])
    assert all(abs(m) <= most + 0.012 for m in moved), (setting, moved)
    assert min(moved) < -0.25 * most and max(moved) > 0.25 * most, (setting, moved)
    print(setting, "ok", [round(m, 3) for m in moved])

# Stamps change from the line's colour: a steady stamp change on top of each line's, and a random one spread round it.
_, alone = lines(10, lineHueDrift=0.6)
_, both = lines(10, lineHueDrift=0.6, valDrift=0.3, dynamics=json.dumps({"value": {"random": {"min": -1.0, "max": -1.0}}}))
for a, b in zip(alone, both):
    ha, hb = colorsys.rgb_to_hsv(*a[0]), colorsys.rgb_to_hsv(*b[0])
    assert abs(turn(ha[0], hb[0])) < 0.01, (ha, hb)
    assert abs(hb[2] - (ha[2] - 0.3)) < 0.012, (ha, hb)
_, both = lines(10, lineHueDrift=0.6, valDrift=0.3, dynamics=json.dumps({"value": {"random": {"min": -1.0, "max": 0.0}}}))
for a, b in zip(alone, both):
    assert abs(turn(colorsys.rgb_to_hsv(*a[0])[0], colorsys.rgb_to_hsv(*b[0])[0])) < 0.012
assert max(spread([colorsys.rgb_to_hsv(*c)[2] for c in line]) for line in both) > 0.1, both
print("stamps on top ok")

# Line Layer Color: some of the layer colour in each line, all of it the most.
blue = dict(layerColorOn=1, layerColorR=0.1, layerColorG=0.2, layerColorB=0.9, layerColorStrength=0.0)
_, got = lines(16, lineLayerColor=1.0, **blue)
shares = []
for line in got:
    t = [(c[2] - COLOR[2]) / (0.9 - COLOR[2]) for c in line]
    assert spread(t) < 0.02, t
    assert abs(line[0][0] - (COLOR[0] + (0.1 - COLOR[0]) * t[0])) < 0.012, line[0]
    shares.append(t[0])
assert min(shares) < 0.3 and max(shares) > 0.7 and -0.01 <= min(shares) and max(shares) <= 1.01, shares
_, got = lines(8, lineLayerColor=0.3, **blue)
assert all((line[0][2] - COLOR[2]) / 0.7 < 0.31 for line in got), got
print("layer colour ok")

# With Change Every Whole Stroke they do nothing.
_, got = lines(4, lineHueDrift=0.6, colorPerLine=1)
assert all(max(abs(a - b) for a, b in zip(c, COLOR)) < 0.012 for line in got for c in line), got

# A second brush layer starts from the line's colour too, not one of its own.
tip = {"name": "Round (built-in)", "spacing": 0.2, "layerAffects": 1, "layerScale": 0.4, "flow": 1.0, "falloff": 0}
layer, got = lines(6, lineHueDrift=1.0, dual=json.dumps(tip))
for line in got:
    hues = [colorsys.rgb_to_hsv(*c)[0] for c in line]
    assert max(abs(turn(h, hues[0])) for h in hues) < 0.012, hues

# Vector lines: every stamp of a line in its colour, the same after saving and opening.
layer, _ = lines(4, raster=False, lineHueDrift=1.0)
PS = 2.0 / oanim.data.document.height


def stamp_colours(layer):
    out = []
    for i in range(4):
        got = {tuple(round(c, 4) for c in s[7:10]) for s in _oanim.traced_line_stamps(layer.id, i, PS)["stamps"]}
        assert len(got) == 1, got
        out.append(got.pop())
    return out


before = stamp_colours(layer)
assert len(set(before)) == 4, before
path = os.path.join(root, "lines.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
assert stamp_colours(oanim.data.layers.active) == before
print("test_line_color_changes ok")
