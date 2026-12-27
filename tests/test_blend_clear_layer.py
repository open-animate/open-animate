"""A raster line that mixes (Smudge or Blend) takes the place of the pixels it covers, alpha too, by how strongly it
lays there (Buffer::k in gpu/raster_traced.cc, read by Under::at and the put-down in raster_stamps_paint): dragged across
a black line on a clear layer, it carries the clear paper beside the line into it, and the line thins and spreads, as the
reference's blenders do. Laid over the layer as plain paint, it could only add: the reference's Painterly blender (400
pixels) dragged across an 80 pixel black line left 0.21 to 0.26 of the line where it crossed, ours all of it (fitted
without a constant of its own: ours leaves 0.23 to 0.27).

Run with:  OpenAnimate --background --python tests/test_blend_clear_layer.py
"""

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def crossed(mode, fill=None, flow=0.3, blur=0.0):
    """A 20-pixel black line along y = 0, then a 60-pixel mixing line (`mode` 1 Smudge, 2 Blend; all it lays picked
    up) dragged down across it; with `fill`, on a layer filled with that colour first. The pixel on the line under the
    blender's middle, and one on the line 80 pixels to its side."""
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    if fill:
        _oanim.layer_raster_fill(layer.id, -200, -200, 200, 200, *fill)
    ops.draw.preset_load(name="Ink")
    wm.set_draw(line_width=20.0 * ps, line_color=(0.0, 0.0, 0.0, 1.0))
    # The tool keeps the last line's mixing settings through a preset: plain paint first.
    for k, v in {"dynamics": "{}", "drawStartTaper": 0.0, "drawEndTaper": 0.0, "stabilizeWindow": 0, "wetPaint": 0,
                 "rasterMode": 0, "rasterBlur": 0.0, "flow": 1.0, "falloff": 0}.items():
        tool(k, v)
    rows = ["%r,%r,1.0,%r" % (x * ps, 0.0, 0.012 * i) for i, x in enumerate((-150.0, 150.0))]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
    wm.set_draw(line_width=60.0 * ps, line_color=(0.0, 0.0, 0.0, 1.0))
    for k, v in {"dynamics": "{}", "spacing": 0.05, "falloff": 1, "flow": flow, "jitter": 0.0, "roundness": 1.0,
                 "drawStartTaper": 0.0, "drawEndTaper": 0.0, "stabilizeWindow": 0, "wetPaint": 1, "rasterMode": mode,
                 "rasterStrength": 1.0, "rasterWetness": 1.0, "rasterPull": 0.7, "rasterBlur": blur,
                 "mixSpace": 0}.items():
        tool(k, v)
    rows = ["%r,%r,1.0,%r" % (0.0, y * ps, 0.004 * i) for i, y in enumerate(range(90, -91, -3))]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
    return layer.raster_pixel(0.5 * ps, 0.5 * ps), layer.raster_pixel(80.5 * ps, 0.5 * ps)


for mode, name in ((1, "Smudge"), (2, "Blend")):
    for flow, blur in ((0.3, 0.0), (1.0, 0.0), (0.3, 0.375)):
        if mode == 1 and blur:
            continue
        under, beside = crossed(mode, flow=flow, blur=blur)
        under_w, _ = crossed(mode, fill=(1.0, 1.0, 1.0, 1.0), flow=flow, blur=blur)
        print(name, flow, blur, "clear", [round(v, 3) for v in under], "white", [round(v, 3) for v in under_w])
        assert abs(beside[3] - 1.0) < 1e-3, (name, "the line away from the blender is as drawn", beside)
        assert under[0] < 0.05, (name, "what stays on a clear layer is the line's black", under)
        # Over white paper there is nothing clear to carry: the layer stays opaque, the line greyed.
        assert abs(under_w[3] - 1.0) < 1e-3, (name, flow, blur, "an opaque layer stays opaque", under_w)
        assert 0.05 < under_w[0] < 0.95, (name, flow, blur, "the line is mixed with the white", under_w)
        # The clear paper carried into the line thins it (Normal put-down left it whole, 1.0, whatever the white did),
        # though not just as much as white paper greys it: a stamp's colour is averaged with what is under it, its
        # alpha isn't. The stamps build up, each mixing again what the last left, so at full flow, twenty to its size,
        # Blend may leave next to nothing of the line.
        assert (0.05 if flow < 1.0 else 0.0) < under[3] < 0.95, (name, flow, blur, "thinned", under, under_w)

print("test_blend_clear_layer: ok")
