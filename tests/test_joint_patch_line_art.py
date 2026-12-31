"""Line Art layers joined by a Joint Patch close the one area they show: the Fill Bucket on a vector layer, Stay Inside Line
Art on a painted one and Trim to Line Art aren't stopped by the lines the patch hides. A piece that is no line art itself
hides nothing of another's: nothing would close the area there.

Run with:  OpenAnimate --background --python tests/test_joint_patch_line_art.py
"""

import oanim

wm, ops = oanim.wm, oanim.ops
DONE = {'FINISHED'}
RED = (1.0, 0.0, 0.0, 1.0)


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == DONE, (setting, value)


def fresh(patched=True, front_art=True, turn=0.0, **options):
    """A bar from -.9 to .1 and one over it from -.15 to .9, their lines alone, joined."""
    global layers, doc, PX
    assert ops.wm.read_homefile(confirmed="1") == DONE
    layers, doc = oanim.data.layers, oanim.data.document
    doc.frame_current = 0
    PX = 2.0 / doc.height
    for name, x0, x1 in (("lower", -0.9, 0.1), ("front", -0.15, 0.9)):
        assert ops.layer.new() == DONE
        l = layers.active
        l.name = name
        assert l.add_primitive("BOX", [(x0, -0.15), (x1, 0.15)], fill=True)
        l.set_shape_style(0, fill=(1.0, 0.9, 0.8, 0.0), has_outline=True, line=(0.0, 0.0, 0.0, 1.0), line_width=0.03)
        l.line_art = name == "lower" or front_art
    layers.active.rotation = turn
    if patched:
        assert ops.mask.joint_add(layers="lower|front", **{"length": "0", "crease": "ALWAYS", **options}) == DONE
    wm.set_draw(line_color=RED, fill_color=RED)


def filled(sample="ALL"):
    """How far right a fill from inside the lower one goes, and how far left."""
    assert ops.layer.new() == DONE
    l = layers.active
    assert ops.draw.fill_bucket(x=str(-0.6 / PX + doc.width / 2), y=str(doc.height / 2), sample=sample, close_gaps="0") == DONE
    xs = [l.points[p][0] for c in l.shapes[0][1] for p in l.curve_points(c)]
    return min(xs), max(xs)


def brush(inside):
    ops.draw.preset_load(name="Ink")
    for k, v in {"dynamics": "{}", "drawStartTaper": 0.0, "drawEndTaper": 0.0, "stabilizeWindow": 0}.items():
        tool(k, v)
    wm.set_draw(line_width=0.05, line_color=RED, stay_inside_line_art=inside)


def across():
    rows = ["%r,0.0,1.0,%r" % (-0.7 + 1.4 * i / 60, 0.012 * i) for i in range(61)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=PX) == DONE


def painted_to():
    """How far right a stroke across, kept inside the line art, is painted."""
    assert ops.layer.new_raster() == DONE
    brush(True)
    across()
    wm.set_draw(stay_inside_line_art=False)
    return max(x / 100 for x in range(-70, 71) if layers.active.raster_pixel(x / 100, 0.0)[3] > 0.5)


# --- The Fill Bucket on a vector layer ---------------------------------------------------------------------------------------
for sample in ("ALL", "LINE_ART"):
    fresh(patched=False)
    left, right = filled(sample)
    assert left < -0.85 and -0.16 < right < -0.1, ("not joined: up to the front one's line", left, right)
    fresh()
    left, right = filled(sample)
    assert left < -0.85 and right > 0.85, ("joined: all of it", left, right)
fresh(turn=30.0)
assert filled()[1] > 0.5, "turned, its corners between"
# A whole crease shows, so it parts the two; ones that end on the way don't. (Straight, there is no corner for one.)
fresh(turn=60.0, length="1", side="0.5")
assert filled()[1] < 0.1, "up to the crease"
fresh(turn=60.0, length="0.3", side="0.5")
assert filled()[1] > 0.5, "round the creases' ends"
fresh(length="1", side="0.5")
assert filled()[1] > 0.85, "straight on, with no crease"
# Only the lower one is line art: its line closes its area alone.
fresh(front_art=False)
left, right = filled("LINE_ART")
assert left < -0.85 and 0.05 < right < 0.15, ("the lower one's own", left, right)

# --- Stay Inside Line Art on a painted layer ------------------------------------------------------------------------------------
fresh(patched=False)
assert painted_to() < -0.1
fresh()
assert painted_to() > 0.6, "over the lines the patch hides"
fresh(front_art=False)
assert painted_to() < 0.15, "up to the lower one's own line"

# --- Trim to Line Art -------------------------------------------------------------------------------------------------------------
fresh()
assert ops.layer.new() == DONE
brush(False)
across()
layers.active.selected = True
assert ops.mesh.select_all() == DONE
ops.mesh.trim_to_line_art()
xs = [layers.active.points[p][0] for p in range(layers.active.point_count)]
assert min(xs) < -0.65 and max(xs) > 0.65, ("not cut between the two", min(xs), max(xs))
print("joint patch line art: ok")
