# Blend with no blur (the reference's Finger tip) drags the colour under it along the line, each stamp keeping a share of
# what the stamp before laid by Stretch (Pull) (gpu/raster_traced.cc, mix_stamp): stamps further apart drag it further,
# the share being a stamp's and not a distance's, and so does a harder tip, laying more of it at each stamp.
#
# Run: OpenAnimate.exe --background --python tests/test_blend_carry.py
import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def red_left(pull, falloff, spacing, blur=0.0, follows=0):
    """A 30-pixel Blend dragged from a red band into a green one: how much red is left on the line's middle row 0, 10,
    25, 50 and 100 pixels past the edge."""
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=30.0 * ps, line_color=(0.0, 0.0, 1.0, 1.0))
    for k, v in {"dynamics": "{}", "spacing": spacing, "falloff": falloff, "antiAliasPx": 0.0, "flow": 1.0,
                 "jitter": 0.0, "roundness": 1.0, "rendering": 2, "blend": 0, "taperOn": 0, "fadeOn": 0,
                 "stabilizeWindow": 0, "rasterMode": 2, "rasterStrength": 1.0, "rasterWetness": 1.0,
                 "rasterPull": pull, "rasterPressure": 0.0, "rasterBlur": blur, "rasterBlurFollows": follows,
                 "rasterBlurSmooth": 0, "mixSpace": 1, "mixLight": 0.2, "wetPaint": 1}.items():
        tool(k, v)
    _oanim.layer_raster_fill(layer.id, -300, -100, 0, 100, 1.0, 0.0, 0.0, 1.0)
    _oanim.layer_raster_fill(layer.id, 0, -100, 300, 100, 0.0, 1.0, 0.0, 1.0)
    rows = ["%r,%r,1.0,%r" % (x * ps, 0.0, 0.004 * i) for i, x in enumerate(range(-150, 151, 4))]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
    return [layer.raster_pixel((d + 0.5) * ps, 0.5 * ps)[0] for d in (0, 10, 25, 50, 100)]


# --- A soft tip at a 1% spacing drags the red as the reference's Finger tip does --------------------------------------
# The reference's (30 pixels, Color Stretch 70%, hardness 50%, 1%): 0.99, 0.95, 0.55, 0.04 at 0, 10, 25, 50 pixels.
soft = red_left(0.7, 8, 0.01)
assert soft[0] > 0.95 and soft[1] > 0.75, ("the red is dragged on past the edge", soft)
assert 0.4 < soft[2] < 0.75 and soft[3] < 0.25 and soft[4] < 0.05, ("and let go of within two widths", soft)

# --- Further with a hard tip, and at a 10% spacing: the same share kept at a third as many stamps ---------------------
hard = red_left(0.7, 0, 0.01)
assert hard[2] > soft[2] + 0.1, ("a hard tip drags it further", soft, hard)
wide = red_left(0.7, 8, 0.1)
assert wide[3] > soft[3] + 0.1, ("stamps further apart carry further", soft, wide)

# --- Pull still decides how far: more keeps more, none keeps only what is under the tip -------------------------------
more = red_left(0.85, 8, 0.01)
less = red_left(0.3, 8, 0.01)
assert more[3] > soft[3] + 0.1 and less[2] < soft[2] - 0.15, ("Pull carries further", less, soft, more)

# --- And lets go of it in the end --------------------------------------------------------------------------------------
assert more[4] < 0.2, ("the red is let go of 100 pixels on", more)

print(soft, hard, wide, less, more)
print("test_blend_carry: OK")
