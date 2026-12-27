"""A raster line that mixes (Smudge or Blend) is put down Normal, its own blend mode left out but Erase
(brush_raster_blend in data/vector.hh, read by raster_stamps_paint in gpu/raster_traced.cc), as the reference's mixing
brushes lay: its Gouache blender, saved as Multiply, smudges and never darkens. Laid by Multiply, what a blender picked
up was multiplied onto the very colour it came from, a yellow band's green going 0.82 to 0.68.

Run with:  OpenAnimate --background --python tests/test_raster_mix_normal.py
"""

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
MULTIPLY = 2


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def drawn(blend, wet, color=(0.0, 0.0, 1.0, 1.0)):
    """A 30-pixel hard line across a yellow layer at `blend`, mixing (Smudge, all it lays picked up) with `wet`: the
    pixel under its middle."""
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=30.0 * ps, line_color=color)
    settings = {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "antiAliasPx": 0.0, "flow": 1.0, "jitter": 0.0,
                "roundness": 1.0, "rendering": 2, "blend": blend, "drawStartTaper": 0.0, "drawEndTaper": 0.0,
                "stabilizeWindow": 0, "wetPaint": int(wet), "rasterMode": 1 if wet else 0, "rasterStrength": 1.0,
                "rasterWetness": 0.0, "rasterPull": 0.0, "rasterPressure": 0.0, "mixSpace": 0}
    for k, v in settings.items():
        tool(k, v)
    _oanim.layer_raster_fill(layer.id, -200, -100, 200, 100, 1.0, 0.82, 0.2, 1.0)
    rows = ["%r,%r,1.0,%r" % (x * ps, 0.0, 0.012 * i) for i, x in enumerate((-60.0, 60.0))]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) in ({"FINISHED"}, {"CANCELLED"})
    return layer.raster_pixel(0.5 * ps, 0.5 * ps)


# A Smudge taking up only what is under it, over plain yellow: Normal or Multiply, the yellow stays as it was.
normal, multiply = drawn(0, True), drawn(MULTIPLY, True)
assert abs(normal[1] - 0.82) < 0.02, ("a smudge over one colour changes nothing", normal)
assert all(abs(a - b) < 1e-6 for a, b in zip(normal, multiply)), ("a mixing line is laid Normal", normal, multiply)

# Plain paint keeps its blend mode: grey multiplied onto the yellow.
grey = drawn(MULTIPLY, False, (0.5, 0.5, 0.5, 1.0))
assert abs(grey[1] - 0.41) < 0.02 and abs(grey[0] - 0.5) < 0.02, ("plain paint still multiplies", grey)

print("test_raster_mix_normal: ok")
