"""A mixing stroke on a raster layer painted as it grows, as the viewport paints it (draw.stroke's live=1), is the
picture painting it whole makes, pixel for pixel. Its stamps mix in order and are settled as soon as they are likely to
stay, going back to a kept step when they change after all (coat_settle_to and coat_steps_back in
gpu/raster_traced.cc), and each stamp's shape is made ahead once: a stabilized end that trails the pen, and a taper that
narrows it, change the newest stamps at every sample.

Run with:  OpenAnimate --background --python tests/test_live_mixing_paint.py
"""

import math

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def stroke(extra, live):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=46.0 * ps, line_color=(0.1, 0.2, 0.9, 1.0))
    settings = {"dynamics": "{}", "spacing": 0.12, "falloff": 1, "antiAliasPx": 1.5, "flow": 0.7, "jitter": 0.0,
                "roundness": 0.8, "rendering": 2, "blend": 0, "stabilizeWindow": 0, "wetPaint": 1, "rasterMode": 1,
                "rasterStrength": 0.7, "rasterWetness": 0.3, "rasterPull": 0.4, "rasterPressure": 0.6,
                "rasterBlur": 0.3, "mixSpace": 0}
    settings.update(extra)
    for k, v in settings.items():
        tool(k, v)
    # Bands of colour with bare layer between, over more than one tile.
    for i, c in enumerate(((1.0, 0.1, 0.0), (0.1, 0.8, 0.1), (0.9, 0.8, 0.0), (0.6, 0.0, 0.7))):
        _oanim.layer_raster_fill(layer.id, -300 + 150 * i, -150, -200 + 150 * i, 150, *c, 1.0 if i % 2 else 0.6)
    rows = []
    for i in range(46):
        t = i / 45.0 * 2.2 * math.pi
        rows.append("%r,%r,%r,%r" % ((-150.0 + 170.0 * math.cos(t) + 50.0 * t) * ps, 90.0 * math.sin(t) * ps,
                                     0.3 + 0.7 * abs(math.sin(1.3 * t)), 0.012 * i))
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps, live=live) == {"FINISHED"}
    return [layer.raster_pixel((x + 0.5) * ps, (y + 0.5) * ps) for y in range(-150, 150, 3) for x in range(-340, 340, 3)]


BRUSHES = {
    "smudge": {},
    "blend": {"rasterMode": 2},
    "carry": {"rasterMode": 3},
    "smudge, trailing end": {"stabilizeWindow": 12},
    "blend, trailing end and taper": {"rasterMode": 2, "stabilizeWindow": 12, "taperOn": 1, "drawEndTaper": 3.0,
                                      "drawStartTaper": 1.0},
    "smudge, cone space, scattered": {"mixSpace": 1, "scattering": 1, "scatter": 0.8, "count": 2,
                                      "stabilizeWindow": 8},
}
seen = []
for name, extra in BRUSHES.items():
    whole, live = stroke(extra, 0), stroke(extra, 1)
    differ = [i for i, (a, b) in enumerate(zip(whole, live)) if a != b]
    assert not differ, (name, len(differ), "of", len(whole), "pixels differ", whole[differ[0]], live[differ[0]])
    seen.append(whole)
    print("%-32s %d pixels the same" % (name, len(whole)))

# The settings took: no two of them paint alike.
assert all(a != b for i, a in enumerate(seen) for b in seen[:i]), "two brushes painted the same"
print("test_live_mixing_paint: ok")
