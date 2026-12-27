# A line that mixes with what is under it (Wet Paint on a raster layer) lays every stamp at its full opacity: its
# Opacity dynamics (random, speed, pressure) are left out, as the reference's colour-mixing brushes do (its Thin Gouache,
# random opacity 0-100%, drew every stamp solid while mixing, and each its own opacity with mixing off; an opacity
# by speed drew fast and slow lines alike while mixing). The same brush on a vector layer, where lines don't mix, keeps
# them (the reference's vector layers draw the random opacity whatever the mixing switch says). A line that carries paint
# of its own (Carry, and a Smudge or a Blend with a second tip, which mix as it does) keeps them too: the reference's, by
# the pen's pressure, its tilt and its speed, lay as little as unmixed.
#
# Run: OpenAnimate.exe --background --python tests/test_mix_opacity_dynamics.py
import json

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops

FIELDS = ("x", "y", "rx", "ry", "angle", "cap", "amount", "r", "g", "b", "depth", "image", "flips")


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def fresh(raster=True, **settings):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    if raster:
        assert ops.layer.new_raster() == {"FINISHED"}
    else:
        assert ops.layer.new() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"] if raster else 2.0 / oanim.data.document.height
    wm.set_draw(line_width=20.0 * ps, line_color=(0.0, 0.0, 0.0, 1.0))
    base = {"dynamics": "{}", "spacing": 0.5, "falloff": 0, "antiAliasPx": 1.6, "flow": 1.0, "jitter": 0.0,
            "roundness": 1.0, "rendering": 2, "blend": 0, "minWidthPx": 0.0, "taperOn": 0, "fadeOn": 0,
            "ribbon": 0, "scattering": 1, "scatter": 0.0, "count": 1, "shapeDynamics": 1, "colorDynamics": 1,
            "opacityJitter": 0.0, "wetPaint": 1, "rasterMode": 1, "rasterStrength": 0.0, "rasterPull": 0.0,
            "rasterWetness": 0.0, "rasterPressure": 0.0}
    base.update(settings)
    # Smudge or Blend turns Wet Paint on: set the switch last.
    base["wetPaint"] = base.pop("wetPaint")
    for k, v in base.items():
        tool(k, v)
    return layer, ps


def dynamics(**channels):
    return json.dumps({name: {inp: {"min": lo, "max": 1.0}} for name, (inp, lo) in channels.items()})


def raster_caps(ps, step_px, step_s=0.004):
    rows = ["%r,%r,1.0,%r" % ((20.0 + step_px * i) * ps, 50.5 * ps, step_s * i)
            for i in range(int(round(300.0 / step_px)) + 1)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
    got, _ = _oanim.raster_traced_stamps()
    return [dict(zip(FIELDS, s))["cap"] for s in got]


RANDOM = dynamics(opacity=("random", 0.0))
SPEED = dynamics(opacity=("speed", 0.2))

# --- Random opacity: every stamp solid while mixing, each its own with Wet Paint off ----------------------------------
layer, ps = fresh(dynamics=RANDOM)
mixing = raster_caps(ps, 4.0)
assert len(mixing) > 20 and all(abs(c - 1.0) < 1e-6 for c in mixing), ("a mixing line lays solid stamps", mixing)
layer, ps = fresh(dynamics=RANDOM, wetPaint=0, rasterMode=0)
plain = raster_caps(ps, 4.0)
assert max(plain) - min(plain) > 0.3, ("a plain line keeps its random opacity", plain)

# --- Opacity by speed: a mixing line's start, at rest, lays as its middle does -----------------------------------------------------
layer, ps = fresh(dynamics=SPEED)
fast = raster_caps(ps, 24.0)
assert all(abs(c - 1.0) < 1e-6 for c in fast), ("a fast mixing line lays solid stamps", fast)
layer, ps = fresh(dynamics=SPEED, wetPaint=0, rasterMode=0)
fast_plain = raster_caps(ps, 24.0)
# A plain line starts at rest, its opacity coming up with its speed; the mixing one laid its start solid too.
assert min(fast_plain) < 0.5 and max(fast_plain) > 0.95, ("a plain line follows its speed", fast_plain)

# --- Carry keeps them, a second tip's Smudge or Blend too; a Smudge or a Blend of one tip lays solid stamps -----------------
PRESSURE = dynamics(opacity=("pressure", 0.2))
SECOND = json.dumps({"dualMode": 1, "layerScale": 1.0})
for mode, second, lays in ((1, "null", 1.0), (2, "null", 1.0), (3, "null", 0.6), (1, SECOND, 0.6), (2, SECOND, 0.6),
                           (3, SECOND, 0.6)):
    layer, ps = fresh(dynamics=PRESSURE, rasterMode=mode, dual=second)
    rows = ["%r,%r,0.5,%r" % ((20.0 + 4.0 * i) * ps, 50.5 * ps, 0.004 * i) for i in range(76)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
    caps = [dict(zip(FIELDS, s))["cap"] for s in _oanim.raster_traced_stamps()[0]]
    assert abs(caps[len(caps) // 2] - lays) < 0.02, ("opacity by pressure", mode, second, lays, caps[len(caps) // 2])

# --- Erasing mixes nothing: a wet eraser keeps its opacity dynamics ---------------------------------------------------
layer, ps = fresh(dynamics=RANDOM, blend=28)
_oanim.layer_raster_fill(layer.id, 0, 0, 400, 100, 0.0, 0.0, 0.0, 1.0)
erasing = raster_caps(ps, 4.0)
assert max(erasing) - min(erasing) > 0.3, ("an eraser keeps its random opacity", erasing)

# --- On a vector layer the line doesn't mix, so the random opacity stays ----------------------------------------------
layer, ps = fresh(raster=False, dynamics=RANDOM)
rows = ["%r,%r,1.0,%r" % ((20.0 + 4.0 * i) * ps, 50.5 * ps, 0.004 * i) for i in range(76)]
assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
caps = [s[5] for s in _oanim.traced_line_stamps(layer.id, 0, ps)["stamps"]]
assert len(caps) > 20 and max(caps) - min(caps) > 0.3, ("a vector line keeps its random opacity", caps)

print("test_mix_opacity_dynamics: OK")
