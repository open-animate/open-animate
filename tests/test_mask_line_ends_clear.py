"""End Lines at Edge with Ends: Brush keeps a cut line's whole round end off the mask's edge however steeply or
shallowly the line meets it (Reach 0: the end just touches the edge), and Reach moves the end's middle that many line
widths past the edge measured straight out from it, not along the line. A line meeting the edge at a shallow angle once
poked its round end into the shape: the end was backed off a radius along the line, which from a slant left it short of
the edge by only a fraction of a radius (and never more than one of the line's segments).

Run with:  OpenAnimate --background --python tests/test_mask_line_ends_clear.py
"""

import math
import pathlib
import tempfile
import xml.etree.ElementTree as ET

import oanim
from oanim import _oanim

ops = oanim.ops
layers = oanim.data.layers

HOLE = 0.3  # the cut-away square's half size (plain lines)
FIELDS = ("x", "y", "rx", "ry", "angle", "cap", "amount", "r", "g", "b", "depth", "image", "flips")


def sdf(x, y, half):
    """Signed distance from (x, y) to the square of half size `half` round 0 (negative inside)."""
    dx, dy = abs(x) - half, abs(y) - half
    outside = math.hypot(max(dx, 0.0), max(dy, 0.0))
    return outside if outside > 0.0 else max(dx, dy)


def fresh():
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    doc = oanim.data.document
    doc.frame_current = 0
    return doc


def hole_layer(half):
    ops.layer.new()
    hole = layers.active
    hole.name = "hole"
    assert hole.add_primitive("BOX", [(-half, -half), (half, half)], fill=True)
    hole.set_shape_style(0, has_outline=False)
    hole.visible = False
    return hole


def svg_rings(doc):
    """The exported line's outlines as rings of document points."""
    path = pathlib.Path(tempfile.mkdtemp(prefix="oanim_ends_clear_")) / "line.svg"
    assert ops.export.svg(filepath=str(path)) == {"FINISHED"}
    svg = "{http://www.w3.org/2000/svg}"
    px = doc.height / 2  # the frame is 2 units tall
    rings = []
    for p in ET.parse(path).getroot().findall(svg + "path"):  # drawn, not the masks' own
        if p.get("fill") != "#000000":
            continue
        nums = [float(v) for v in p.get("d").replace("M", " ").replace("L", " ").replace("Z", " ").split()]
        rings.append([((x - doc.width / 2) / px, (doc.height / 2 - y) / px) for x, y in zip(nums[0::2], nums[1::2])])
    assert rings, "the line's outline"
    return rings


# --- A plain Round line (SVG export draws it by its outline) -------------------------------------------------------
# It comes in through the hole's left side steeply and leaves through its top at 14 degrees.
doc = fresh()
hole_layer(HOLE)
ops.layer.new()
art = layers.active
art.name = "art"
ops.draw.preset_load(name="Ink")
art.add_curve([(-0.9 + 0.09 * i, 0.25 * (-0.9 + 0.09 * i) + 0.28) for i in range(21)], fill=False)
R = 0.03
art.set_shape_style(0, line_width=2 * R, line=(0.0, 0.0, 0.0, 1.0))
layers.active = art
assert ops.mask.add(layer=str(art.id), sources="hole", mode="SUBTRACT", end_lines="1") == {"FINISHED"}
assert ops.mask.set(layer=str(art.id), index="0", ends="BRUSH", reach="0") == {"FINISHED"}
assert not art.line_shows(0.0, 0.28) and art.line_shows(0.5, 0.405)


def exit_side(rings):
    """The outline points of the run after the hole (it left through the top)."""
    return [(x, y) for ring in rings if max(x for x, _ in ring) > 0.5 for x, y in ring]


def entry_side(rings):
    """The run before it (it came in through the left side)."""
    return [(x, y) for ring in rings if min(x for x, _ in ring) < -0.5 for x, y in ring]


rings = svg_rings(doc)
deepest = min(sdf(x, y, HOLE) for ring in rings for x, y in ring)
assert deepest > -2e-3, ("Reach 0: no part of the round ends inside the hole", deepest)
for side, what in ((exit_side(rings), "the shallow exit"), (entry_side(rings), "the steep entry")):
    assert side, what
    nearest = min(sdf(x, y, HOLE) for x, y in side)
    assert nearest < 1e-3, ("Reach 0: the end touches the edge", what, nearest)



def half_width(rings, x=0.7):
    """The outline's half width across the line at x (the line's own: its anti-aliasing is centred on its edge)."""
    ys = []
    for ring in rings:
        for k in range(len(ring)):
            (x0, y0), (x1, y1) = ring[k], ring[(k + 1) % len(ring)]
            if (x0 <= x) != (x1 <= x):
                ys.append(y0 + (x - x0) / (x1 - x0) * (y1 - y0))
    return (max(ys) - min(ys)) * math.cos(math.atan(0.25)) / 2


RS = half_width(rings)
assert abs(RS - R) < 1e-3 * R, (RS, R)

# Reach 1: the end's middle a radius past the edge, measured straight out from it, so its tip a width in.
assert ops.mask.set(layer=str(art.id), index="0", reach="1") == {"FINISHED"}
rings = svg_rings(doc)
deepest = min(sdf(x, y, HOLE) for x, y in exit_side(rings))
assert abs(deepest + 2 * RS) < 1e-3, ("Reach 1: the tip a width into the hole at the shallow exit", deepest, -2 * RS)
deepest = min(sdf(x, y, HOLE) for x, y in entry_side(rings))
assert abs(deepest + 2 * RS) < 1e-3, ("Reach 1: and at the steep entry", deepest, -2 * RS)

# Reach 0.5: the end's middle on the edge, its tip a radius in.
assert ops.mask.set(layer=str(art.id), index="0", reach="0.5") == {"FINISHED"}
rings = svg_rings(doc)
deepest = min(sdf(x, y, HOLE) for x, y in exit_side(rings))
assert abs(deepest + RS) < 1e-3, ("Reach 0.5: the tip a radius into the hole", deepest, -RS)

# Reach 2 from both sides meets in the middle: one line again, through the hole.
assert ops.mask.set(layer=str(art.id), index="0", reach="2") == {"FINISHED"}
assert len([r for r in svg_rings(doc) if max(x for x, _ in r) > 0.5 and min(x for x, _ in r) < -0.5]) == 1


# --- A stamped (Traced) line: each stamp kept off the edge whole ---------------------------------------------------
def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


doc = fresh()
ps = 2.0 / doc.height
ops.draw.preset_load(name="Ink")
oanim.wm.set_draw(line_width=10.0 * ps, line_color=(0.0, 0.0, 0.0, 1.0))
for k, v in {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "antiAliasPx": 2.5, "flow": 1.0, "jitter": 0.0,
             "roundness": 1.0, "rendering": 2, "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0,
             "stabilizeWindow": 0, "stabilizeSettle": 0, "stabilizeBySpeed": 0, "sharpenCorners": 0,
             "postCorrection": 0, "animMiddle": 0}.items():
    tool(k, v)
assert ops.layer.new() == {"FINISHED"}
line = layers.active
# In the document's pixels: in through the hole's left side steeply, out through its top at 15 degrees.
slope = math.tan(math.radians(15.0))
samples = [(-200.0 + 8.0 * i, slope * (-200.0 + 8.0 * i) + 50.0, 1.0, 0.012 * i, 0.0, 0.0) for i in range(51)]
rows = ";".join("%r,%r,%r,%r,%r,%r" % (x * ps, y * ps, p, t, tx, ty) for x, y, p, t, tx, ty in samples)
assert ops.draw.stroke(samples=rows, pixel=ps) == {"FINISHED"}
STAMP_HOLE = 60.0 * ps
hole_layer(STAMP_HOLE)
layers.active = line
assert ops.mask.add(layer=str(line.id), sources="hole", mode="SUBTRACT", end_lines="1") == {"FINISHED"}
assert ops.mask.set(layer=str(line.id), index="0", ends="BRUSH", reach="0") == {"FINISHED"}
dabs = _oanim.traced_line_stamps(line.id, 0)["dabs"]
assert dabs
# Each stamp's own radius (d[6], its pixels): its square is grown by its anti-aliased edge's outer half.
full = max(d[6] * ps for d in dabs)
worst = min(sdf(d[0], d[1], STAMP_HOLE) - d[6] * ps for d in dabs)
assert worst > -0.05 * full, ("Reach 0: no stamp reaches into the hole", worst / full)
after = [d for d in dabs if d[0] > 0.0]
assert after and min(sdf(d[0], d[1], STAMP_HOLE) - d[6] * ps for d in after) < 0.5 * full, "the line goes up to the edge"

# Reach 1: past the edge by a width straight out from it, at the shallow exit too.
assert ops.mask.set(layer=str(line.id), index="0", reach="1") == {"FINISHED"}
dabs = _oanim.traced_line_stamps(line.id, 0)["dabs"]
after = [d for d in dabs if d[0] > 0.0]
deepest = min(sdf(d[0], d[1], STAMP_HOLE) for d in after)
assert deepest < -0.8 * full, ("Reach 1: the end's middle a radius into the hole", deepest / full)
assert deepest > -1.2 * full, ("but no further", deepest / full)
# And going into the hole (its left side, steeply): on past that edge as far.
before = [d for d in dabs if d[0] < 0.0]
deepest = min(sdf(d[0], d[1], STAMP_HOLE) for d in before)
assert -1.2 * full < deepest < -0.8 * full, ("Reach 1, going in: the end's middle a radius into the hole", deepest / full)

print("mask_line_ends_clear: ok")
