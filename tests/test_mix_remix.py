"""A mixing stamp mixes a pixel the stroke has already covered (gpu/raster_traced.cc, paint_stamp): each stamp moves
what shows there toward the colour it mixed by how strongly it lays, as the reference's blenders do, so a Blend's blur
builds up stamp after stamp. Before, a pixel the line had covered fully took no more from later stamps, and laying
twelve times as many stamps blurred no more than one.

Run with:  OpenAnimate --background --python tests/test_mix_remix.py
"""

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def fresh(extra=None):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=40.0 * ps, line_color=(0.0, 0.0, 1.0, 1.0))
    settings = {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "antiAliasPx": 0.0, "flow": 1.0, "jitter": 0.0,
                "roundness": 1.0, "rendering": 2, "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0,
                "stabilizeWindow": 0, "wetPaint": 1, "rasterMode": 2, "rasterStrength": 1.0, "rasterWetness": 0.0,
                "rasterPull": 0.0, "rasterPressure": 0.0, "rasterBlur": 0.3, "rasterBlurFollows": 0,
                "rasterBlurSmooth": 0, "mixSpace": 0}
    settings.update(extra or {})
    for k, v in settings.items():
        tool(k, v)
    return layer, ps


def red(layer, ps, x, y=0.0):
    return layer.raster_pixel((x + 0.5) * ps, (y + 0.5) * ps)[0]


def blur_width(spacing):
    """A Blend stroke along the border of red (left) and green (right): how many pixels across the border, on the
    stroke's middle row, lie between 10% and 90% red."""
    layer, ps = fresh({"spacing": spacing})
    _oanim.layer_raster_fill(layer.id, -200, -100, 0, 100, 1.0, 0.0, 0.0, 1.0)
    _oanim.layer_raster_fill(layer.id, 0, -100, 200, 100, 0.0, 1.0, 0.0, 1.0)
    rows = ["%r,%r,1.0,%r" % (0.0, y * ps, 0.012 * i) for i, y in enumerate((-60.0, 60.0))]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
    reds = [red(layer, ps, x) for x in range(-40, 40)]
    assert reds[0] > 0.95 and reds[-1] < 0.05, ("the bands stay red and green past the stroke", reds[0], reds[-1])
    return sum(1 for r in reds if 0.1 < r < 0.9), reds


# --- The blur builds up stamp after stamp ----------------------------------------------------------------------------
# A hard 40-pixel Blend whose blur is 30% of its radius (6 pixels) along the border. One stamp alone blurs the border
# about 6 pixels wide; with stamps 2 pixels apart, each pixel of the middle row is blurred again by about 20 stamps and
# the border spreads well past that. Before, the first stamp to cover a pixel was the only one it took, whatever the
# spacing.
few, few_reds = blur_width(0.5)
many, many_reds = blur_width(0.05)
assert many >= few + 6, ("more stamps, more blur", few, many, few_reds, many_reds)
assert many >= 14, ("built-up blur", many, many_reds)

# --- Smudge: a blender under 100% Flow mixes again; at 100%, or laying paint of its own, only where it first covers --
# A Smudge dragged from red into green. A blender (Color Pickup 100%) at Flow 50%: each later stamp, carrying the green
# it has taken up, keeps mixing the pixels it passes, so 10 pixels into the green the red is mostly gone (0.21; laid
# only where first covered it stayed 0.73). At full Flow a covered pixel takes only the stamp that first covered it,
# as the reference's Blend and Finger tip do (0.86), and so does a brush laying paint of its own (Pickup 50%, 0.34),
# as the reference's Paint and apply keeps the colours under its white.
def smudge(pickup, flow):
    layer, ps = fresh({"rasterMode": 1, "rasterStrength": pickup, "rasterPull": 0.0, "flow": flow})
    _oanim.layer_raster_fill(layer.id, -200, -100, 0, 100, 1.0, 0.0, 0.0, 1.0)
    _oanim.layer_raster_fill(layer.id, 0, -100, 200, 100, 0.0, 1.0, 0.0, 1.0)
    rows = ["%r,%r,1.0,%r" % (x * ps, 0.0, 0.012 * i) for i, x in enumerate((-30.0, 60.0))]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
    return [red(layer, ps, x) for x in (-20, 0, 10, 30)]


blender = smudge(1.0, 0.5)
assert blender[2] < 0.35, ("a blender under 100% Flow mixes again", blender)
full = smudge(1.0, 1.0)
assert abs(full[2] - 0.855) < 0.03, ("laid where first covered at full Flow", full)
paint = smudge(0.5, 0.5)
assert abs(paint[2] - 0.341) < 0.03 and abs(paint[0] - 0.686) < 0.03, ("paint of its own: where first covered", paint)

print("test_mix_remix: ok")
