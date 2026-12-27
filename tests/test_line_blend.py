"""A line's blend mode (the brush plan's stage 8, part 3): how a finished line is laid on what is under it, on its own
layer's pixels. A Fitted line on a raster layer now takes its blend mode as a Traced one does (brush_dynamics.hh's
brush_put_down, the rules the GPU's LineBlend program follows for vector lines, each layer with one drawn into an image
of its own): Multiply darkens what is there, Erase takes it away, Behind paints under it, Screen lightens paint (and
over nothing lays nothing), Hue takes the line's hue, Replace Alpha takes the alpha toward the line's
opacity. Normal lays it over as before.

The GPU draws vector lines; background runs have no GL, so this paints raster layers.

Run with:  OpenAnimate --background --python tests/test_line_blend.py
"""

import oanim

wm, ops = oanim.wm, oanim.ops
ORANGE = (0.9, 0.6, 0.1, 1.0)
BLUE = (0.1, 0.4, 0.9, 1.0)
NORMAL, MULTIPLY, SCREEN, HUE, ERASE, BEHIND, REPLACE_ALPHA = 0, 2, 8, 23, 28, 29, 30


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def q8(v):
    return round(min(max(v, 0.0), 1.0) * 255.0) / 255.0


def line(ps, color, blend, points):
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    wm.set_draw(line_width=30.0 * ps, line_color=color)
    for k, v in {"dynamics": "{}", "spacing": 0.1, "flow": 1.0, "drawStartTaper": 0.0,
                 "drawEndTaper": 0.0, "drawPressure": 0, "drawOpacityPressure": 0, "rendering": 0, "mergedAlpha": 0,
                 "grain": 0, "blend": blend}.items():
        tool(k, v)
    rows = ["%r,%r,1.0,%r" % (x * ps, y * ps, 0.012 * i) for i, (x, y) in enumerate(points)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}


def crossed(blend, color=BLUE):
    """An orange line across, then a line down through it by `blend`: the pixels where they cross, where only the
    second one is, and where only the first is."""
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    ps = 2.0 / doc.height
    assert ops.layer.new_raster() == {"FINISHED"}
    layer = oanim.data.layers.active
    line(ps, ORANGE, NORMAL, [(-200.0 + 5.0 * i, 0.0) for i in range(81)])
    line(ps, color, blend, [(0.0, -150.0 + 5.0 * i) for i in range(61)])
    px = lambda x, y: layer.raster_pixel((x + 0.5) * ps, (y + 0.5) * ps)
    return px(0, 0), px(0, 100), px(100, 0)


def straight(p):
    """Its colour, not premultiplied."""
    return tuple(c / p[3] for c in p[:3]) if p[3] > 0 else (0.0, 0.0, 0.0)


def close(a, b, tolerance=0.01):
    return all(abs(x - y) <= tolerance for x, y in zip(a, b))


# --- Normal: over, as before ------------------------------------------------------------------------------------------
cross, only_new, only_old = crossed(NORMAL)
assert close(cross, BLUE) and close(only_new, BLUE) and close(only_old, ORANGE), (cross, only_new, only_old)

# --- Multiply: what is there times the line's colour (over white where nothing is) ------------------------------------
cross, only_new, only_old = crossed(MULTIPLY)
assert close(straight(cross), [q8(a) * q8(b) for a, b in zip(ORANGE, BLUE)]) and cross[3] > 0.99, cross
assert close(straight(only_new), BLUE[:3]) and close(only_old, ORANGE), (only_new, only_old)

# --- Erase: takes away what is there, lays nothing -----------------------------------------------------------------
cross, only_new, only_old = crossed(ERASE)
assert cross[3] < 0.01 and only_new[3] < 0.01 and close(only_old, ORANGE), (cross, only_new)

# --- Behind: under what is there --------------------------------------------------------------------------------------
cross, only_new, only_old = crossed(BEHIND)
assert close(cross, ORANGE) and close(only_new, BLUE), (cross, only_new)

# --- Screen: lighter where there is paint; over nothing it lays nothing (it works only on paint already there) -------
cross, only_new, only_old = crossed(SCREEN)
assert only_new[3] < 0.01, only_new
want = [1.0 - (1.0 - q8(a)) * (1.0 - q8(b)) for a, b in zip(ORANGE[:3], BLUE[:3])]
assert cross[3] > 0.99 and close(straight(cross), want), (cross, want)

# --- Hue: the line's hue at what is there's saturation and lightness --------------------------------------------------
cross, only_new, only_old = crossed(HUE)
assert cross[3] > 0.99 and straight(cross)[2] > straight(cross)[0], ("toward blue's hue", cross)

# --- Replace Alpha: the alpha taken to the line's opacity ------------------------------------------------------------
cross, only_new, only_old = crossed(REPLACE_ALPHA, color=BLUE[:3] + (0.5,))
assert abs(cross[3] - 0.5) < 0.01 and abs(only_new[3] - 0.5) < 0.01, (cross, only_new)
assert close(straight(cross), BLUE[:3]), cross

print("test_line_blend: all passed")
