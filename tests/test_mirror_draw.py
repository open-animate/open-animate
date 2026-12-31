"""Drawing with Mirror X on: a layer's strokes are drawn on both sides of its own vertical axis (through its origin, turned
as it is). On a raster layer both halves are painted as the line goes, exactly each other's reflection, tips, scattering
and mixing too, and where they cross the axis the paint is no darker than one stroke's; the eraser's too. On a vector
layer the line gets its image, its brush's tip turned over, also in the line still being drawn; an eraser cuts both
sides and the Fill Pen paints both.

Run with:  OpenAnimate --background --python tests/test_mirror_draw.py
"""

import math

import oanim
from oanim import _oanim

wm, ops, layers = oanim.wm, oanim.ops, oanim.data.layers


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def fresh(raster, width_px=24.0, mirror=True, **settings):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    if raster:
        assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_reset(name="Ink")
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    layer = layers.active
    ps = layer.raster_info["pixel_size"] if raster else 2.0 / 1080.0
    wm.set_draw(line_width=width_px * ps, line_color=(1.0, 0.0, 0.0, 1.0))
    for k, v in {"dynamics": "{}", "taperOn": 0, "fadeOn": 0, **settings}.items():
        tool(k, v)
    if mirror:
        assert ops.layer.mirror_x_set(on="1") == {"FINISHED"}
    return layer, ps


def stroke(points, ps, **extra):
    rows = ["%r,%r,1.0,%r" % (x * ps, y * ps, 0.01 * i) for i, (x, y) in enumerate(points)]
    return ops.draw.stroke(samples=";".join(rows), pixel=ps, **extra)


def pixels(layer, ps, x0, x1, y0, y1):
    return {(x, y): layer.raster_pixel((x + 0.5) * ps, (y + 0.5) * ps)
            for x in range(x0, x1) for y in range(y0, y1)}


def mirrored(got):
    return all(got[(x, y)] == got[(-1 - x, y)] for x, y in got)


wave = [(20 + 3 * i, 25 * math.sin(i / 4.0)) for i in range(25)]
across = [(-30 + 3 * i, 1.7 * i) for i in range(30)]

# --- Raster: exactly mirrored, whatever the brush does --------------------------------------------------------------
kinds = {
    "plain": {},
    "scattered": {"scattering": 1, "scatter": 1.0, "count": 3, "jitter": 6.28, "roundness": 0.4},
    "faint": {"flow": 0.3, "rendering": 0},
    "smudge": {"wetPaint": 1, "rasterMode": 1},
}
for name, settings in kinds.items():
    for path in (wave, across):
        for live in ("0", "1"):
            layer, ps = fresh(True, **settings)
            assert stroke(path, ps, live=live) == {"FINISHED"}, (name, live)
            got = pixels(layer, ps, -110, 110, -45, 70)
            assert mirrored(got), (name, live)
            painted = sum(p[3] > 0.02 for p in got.values())
            assert painted > 500, (name, painted)

# Its own half as it would be without: nothing is lost where they don't meet.
out = [(x + 60, y) for x, y in wave]
layer, ps = fresh(True, flow=0.3, rendering=0)
assert stroke(out, ps) == {"FINISHED"}
both = pixels(layer, ps, 0, 200, -60, 60)
layer, ps = fresh(True, mirror=False, flow=0.3, rendering=0)
assert stroke(out, ps) == {"FINISHED"}
assert both == pixels(layer, ps, 0, 200, -60, 60)
assert max(p[3] for p in pixels(layer, ps, -200, 0, -60, 60).values()) == 0.0

# Straight across the axis, faint: no darker in the middle than one stroke.
layer, ps = fresh(True, mirror=False, flow=0.2, rendering=0)
flat = [(-60 + 4 * i, 0) for i in range(31)]
assert stroke(flat, ps) == {"FINISHED"}
one = max(p[3] for p in pixels(layer, ps, -10, 10, -10, 10).values())
layer, ps = fresh(True, flow=0.2, rendering=0)
assert stroke(flat, ps) == {"FINISHED"}
two = max(p[3] for p in pixels(layer, ps, -10, 10, -10, 10).values())
assert abs(one - two) < 0.03, (one, two)

# One undo step for both halves, and the eraser takes both.
ops.ed.undo()
assert max(p[3] for p in pixels(layer, ps, -60, 60, -10, 10).values()) == 0.0
ops.ed.redo()
tool("flow", 1)
assert stroke([(60, -30), (60, 30)], ps, erase="1") == {"FINISHED"}
got = pixels(layer, ps, -60, 60, -10, 10)
assert mirrored(got) and got[(58, 0)][3] == 0.0 and got[(-59, 0)][3] == 0.0 and got[(0, 0)][3] > 0.1

# --- Vector: the line and its image, the tip turned over -----------------------------------------------------------
layer, ps = fresh(False, roundness=0.3, tipAngle=0.5)
assert stroke(wave, ps) == {"FINISHED"}
assert layer.shape_count == 2 and layer.curve_count == 2
n = layer.point_count // 2
for (x, y, _), (u, v, _) in zip(layer.points[:n], layer.points[n:]):
    assert abs(x + u) < 1e-5 and abs(y - v) < 1e-5
a, b = (_oanim.traced_line_stamps(layer.id, s, ps)["stamps"] for s in (0, 1))
assert len(a) > 5 and len(a) == len(b), (len(a), len(b))
for p, q in zip(a, b):
    assert abs(p[0] + q[0]) < 0.01 and abs(p[1] - q[1]) < 0.01, (p, q)
    turn = (p[4] + q[4]) % math.pi
    assert min(turn, math.pi - turn) < 1e-3 and p[12] != q[12], (p, q)

# While it is drawn, the line and its image lie where they do once it is finished, stamp for stamp: the image's handles
# turned over in its setup too (laid on another bend, its scattered stamps slid along the line and moved at the lift).
layer, ps = fresh(False, scattering=1, scatter=1.0, count=2, jitter=6.28, roundness=0.4)
drawn = [(x * ps, y * ps, 1.0, 0.01 * i) for i, (x, y) in enumerate(wave)]
live = [_oanim.draw_live_dabs(drawn, ps, len(drawn), carried=True, mirror=side) for side in (False, True)]
assert stroke(wave, ps) == {"FINISHED"} and layer.shape_count == 2
for side, shown in enumerate(live):
    done = _oanim.traced_line_stamps(layer.id, side, 2.0 / 1080.0)["dabs"]
    # (The pen still down, the line ends a little short of where the lift takes it.)
    assert len(done) >= len(shown) > 100, (side, len(done), len(shown))
    off = max(math.hypot(p[0] - q[0], p[1] - q[1]) for p, q in zip(done, shown[:-10])) / ps
    assert off < 0.5, (side, off)

# --- Vector erasing: both sides cut ---------------------------------------------------------------------------------
layer, ps = fresh(False)
assert stroke([(-100, 0), (-50, 0), (50, 0), (100, 0)], ps) == {"FINISHED"}
assert ops.layer.mirror_x_set(on="0") == {"FINISHED"}
ops.draw.preset_load(name="Stroke Eraser")
wm.set_draw(fill_size=20 * ps, use_pressure=False, stabilization=0.0)
assert ops.layer.mirror_x_set(on="1") == {"FINISHED"}
assert stroke([(60, -30), (60, 0), (60, 30)], ps) == {"FINISHED"}
xs = sorted(round(p[0] / ps, 2) for p in layer.points)
assert all(abs(x + y) < 0.2 for x, y in zip(xs, reversed(xs))), xs
assert not any(52 < abs(x) < 68 for x in xs), xs

# --- The Fill Eraser: a hole each side, once (its pieces were mirrored again as new artwork, over each other) ------------
layer, ps = fresh(False)
layer.add_curve([(-0.6, -0.4), (0.6, -0.4), (0.6, 0.4), (-0.6, 0.4)], closed=True, fill=True)
ops.draw.preset_load(name="Fill Eraser")
wm.set_draw(fill_size=20 * ps, use_pressure=False)
assert stroke([(100, 0), (140, 20)], ps) == {"FINISHED"}
assert layer.shape_count == 1 and layer.curve_count == 3, (layer.shape_count, layer.curve_count)
assert not layer.shape_contains(0, (120 * ps, 10 * ps)) and not layer.shape_contains(0, (-120 * ps, 10 * ps))
# What is drawn next is mirrored as ever.
ops.draw.preset_load(name="Ink")
assert stroke([(200, 0), (240, 20)], ps) == {"FINISHED"}
assert layer.shape_count == 3, layer.shape_count

# --- The Fill Pen: a blob each side; one across the axis is one shape ----------------------------------------------
layer, ps = fresh(False)
ops.draw.preset_load(name="Fill Pen")
wm.set_draw(fill_size=40 * ps, use_pressure=False, stabilization=0.0)
assert stroke([(80, 0), (100, 10), (120, 0)], ps) == {"FINISHED"}
assert layer.shape_count == 2
assert stroke([(80, 0), (80, 50)], ps) == {"FINISHED"}
assert layer.shape_count == 2
xs = sorted(p[0] / ps for p in layer.points)
assert all(abs(x + y) < 0.5 for x, y in zip(xs, reversed(xs))), xs

# --- A mirrored line's brush is the same once saved and opened again (its tip's turning over was let go of) ------------
import os
import tempfile

layer, ps = fresh(False, roundness=0.3)
assert stroke([(60, -30), (100, 20), (160, 30)], ps) == {"FINISHED"}
brushes = [layer.shape_brush(i) for i in range(layer.shape_count)]
assert len(brushes) == 2 and brushes[0] != brushes[1], brushes
turns = layer.stamp_turns
with tempfile.TemporaryDirectory() as folder:
    path = os.path.join(folder, "mirrored.oanim")
    assert ops.wm.save_copy(filepath=path) == {"FINISHED"}
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {"FINISHED"}
layer = layers.active
assert [layer.shape_brush(i) for i in range(2)] == brushes
assert layer.stamp_turns == turns

# --- On a posed frame (Edit Frame 0), the layer following one bone: each side is still the other's image on frame 0 ----
def on_a_bone(mode):
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    ops.layer.new_bone()
    rig = layers.active.id
    ops.armature.bone_add(name="arm", head_x="0", head_y="0", tail_x="0.6", tail_y="0")
    ops.layer.new()
    layers.active.name = "Art"
    if layers.active.parent is None:
        ops.layer.move_to_group(group=str(rig))
        layers.active = layers["Art"]
    assert ops.layer.parent_bone_set(bone="arm") == {"FINISHED"}
    assert ops.layer.mirror_x_set(on="1") == {"FINISHED"}
    doc.frame_current = 10
    next(l for l in layers.all() if l.id == rig).bone_set("arm", angle=0.7)
    layers.active = layers["Art"]
    assert wm.set_edit_mode("EDIT_FRAME_0") is None or wm.edit_mode() == "EDIT_FRAME_0"
    ops.draw.preset_load(name=mode)
    return layers["Art"], 2.0 / 1080.0


layer, ps = on_a_bone("Fill Pen")
wm.set_draw(fill_size=40 * ps, use_pressure=False, stabilization=0.0)
assert stroke([(120, 80), (160, 100), (220, 90)], ps) == {"FINISHED"}
oanim.data.document.frame_current = 0
assert layer.shape_count == 2, layer.shape_count
xs = sorted(p[0] / ps for p in layer.points)
assert all(abs(x + y) < 0.5 for x, y in zip(xs, reversed(xs))), xs

# --- Erased on a posed frame, the two sides' bones sized unlike each other: each other's image at rest ----------------
for eraser in ("Stroke Eraser", "Fill Eraser"):
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.auto_key = True
    doc.frame_current = 0
    ops.layer.new_bone()
    rig = layers.active
    sides = {}
    # (Thin lines: a line keeps its width on a sized bone, and what is taken clears it.)
    wm.set_draw(line_width=.0002)
    for side, sign in (("L", 1), ("R", -1)):
        layers.active = rig
        assert ops.armature.bone_add(name="arm_" + side, head_x=str(.3 * sign), head_y="0", tail_x=str(.7 * sign), tail_y="0",
                                     parent="") == {"FINISHED"}
        ops.armature.select_none()
        ops.layer.new()
        art = layers.active
        art.name = "Art_" + side
        if art.parent is None:
            ops.layer.move_to_group(group=str(rig.id))
        box = [(.25 * sign, -.15), (.75 * sign, -.15), (.75 * sign, .15), (.25 * sign, .15)]
        art.add_curve(box if side == "L" else [box[1], box[0], box[3], box[2]], closed=True, fill=True)
        sides[side] = art.id
        ops.layer.select_none()
        layers.active = art
        assert ops.layer.parent_bone_set(bone="arm_" + side) == {"FINISHED"}
    by = {side: next(l for l in layers.all() if l.id == i) for side, i in sides.items()}
    layers.active = by["L"]
    assert ops.layer.mirror_x_set(on="1") == {"FINISHED"}
    doc.frame_current = 10
    rig.bone_set("arm_L", scale=1.5)
    rig.bone_set("arm_R", scale=.7)
    doc.frame_current = 11
    doc.frame_current = 10
    layers.active = by["L"]
    wm.set_edit_mode("EDIT_FRAME_0")
    ops.draw.preset_load(name=eraser)
    wm.set_draw(fill_size=.12, use_pressure=False, stabilization=0.0)
    assert ops.draw.stroke(samples="0.6,-0.5,1,0;0.6,0,1,.1;0.6,0.5,1,.2", pixel=2.0 / 1080.0) == {"FINISHED"}
    doc.frame_current = 0
    if eraser == "Stroke Eraser":
        left, right = (sorted((round(abs(p[0]), 2), round(p[1], 2)) for p in by[side].points) for side in ("L", "R"))
        assert len(left) == len(right) > 4, (left, right)
        assert all(math.dist(a, b) < .015 for a, b in zip(left, right)), (left, right)
    else:
        left, right = ({(x, y) for x in range(255, 746, 5) for y in range(-140, 141, 20)
                        if any(by[side].shape_contains(i, (sign * x / 1000, y / 1000)) for i in range(by[side].shape_count))}
                       for side, sign in (("L", 1), ("R", -1)))
        assert 400 < len(left) < 1400 and len(left ^ right) < 20, (len(left), len(right), len(left ^ right))

# --- Two lines with a point in one place, not joined: their other sides aren't joined there either -------------------------
ops.wm.read_homefile(confirmed="1")
layer = layers.active
assert ops.layer.mirror_x_set(on="1") == {"FINISHED"}
layer.add_curve([(0.0, 0.3), (0.3, 0.0), (0.6, 0.1)])
ops.mesh.select_all()
layer.add_curve([(0.3, -0.4), (0.3, 0.0), (0.4, 0.5)])
ops.mesh.select_none()
runs = [set(layer.curve_points(c)) for c in range(layer.curve_count)]
assert len(runs) == 4, runs
assert [len(a & b) for i, a in enumerate(runs) for b in runs[:i]].count(0) == 5, runs
assert len(layer.points) == 11, "only the first line's end on the axis is both sides'"

# --- Cut across, a pair's new points are each other's images, so moving one side takes the whole other side along ----------
for tool_name, seed in ((t, s) for t in ("Fill Eraser", "Stroke Eraser") for s in (1, 4, 9)):
    ops.wm.read_homefile(confirmed="1")
    layer = layers.active
    assert ops.layer.mirror_x_set(on="1") == {"FINISHED"}
    r = 0.12 + 0.01 * seed
    ring = [(0.5 + r * math.cos(a * math.tau / 50), 0.07 * seed - 0.2 + r * math.sin(a * math.tau / 50)) for a in range(51)]
    ops.draw.preset_load(name="Ink")
    wm.set_draw(line_width=0.012, fill=True, weld=False, stabilize_window=0)
    assert ops.draw.stroke(samples=";".join("%r,%r,1,%r" % (x, y, .01 * i) for i, (x, y) in enumerate(ring)), pixel=1 / 540) == {"FINISHED"}
    ops.draw.preset_load(name=tool_name)
    wm.set_draw(fill_size=0.06, line_width=0.06, erase="BOTH", stabilize_window=0)
    c, s = 0.4 * math.cos(0.33 * seed), 0.4 * math.sin(0.33 * seed)
    cut = [(0.5 + 0.3 * r + c * t / 10, 0.07 * seed - 0.2 - 0.2 * r + s * t / 10) for t in range(-10, 11)]
    assert ops.draw.stroke(samples=";".join("%r,%r,1,%r" % (x, y, .01 * i) for i, (x, y) in enumerate(cut)), pixel=1 / 540) == {"FINISHED"}
    was = [tuple(p[:2]) for p in layer.points]
    right = [i for i, p in enumerate(was) if p[0] > 0]
    assert 6 < len(right) == len(was) - len(right), (tool_name, seed, len(right), len(was))
    assert all(min(math.dist((-x, y), q) for q in was) < 1e-5 for x, y in was), (tool_name, seed, "not each other's images")
    ops.mesh.select_none()
    layer.select_points(right)
    assert ops.mesh.translate(move_x="0.1", move_y="0.15") == {"FINISHED"}
    for i, (x, y) in enumerate(tuple(p[:2]) for p in layer.points):
        way = 0.1 if i in right else -0.1
        assert math.dist((x, y), (was[i][0] + way, was[i][1] + 0.15)) < 1e-4, (tool_name, seed, i, was[i], (x, y))

# --- A gap cut in the middle of one long segment, no point taken away: each side is cut once, nothing laid over it ---------
ops.wm.read_homefile(confirmed="1")
layer = layers.active
layer.add_curve([(0.2, 0.3), (0.9, 0.3)])
layer.add_curve([(-0.2, 0.3), (-0.9, 0.3)])
assert ops.layer.mirror_x_set(on="1") == {"FINISHED"}
ops.mesh.select_none()
ops.draw.preset_load(name="Stroke Eraser")
wm.set_draw(line_width=0.06, erase="LINES", stabilize_window=0)
assert ops.draw.stroke(samples="0.5,0.2,1,0;0.5,0.3,1,.1;0.5,0.4,1,.2", pixel=1 / 540) == {"FINISHED"}
ends = sorted(round(p[0], 2) for p in layer.points)
assert layer.curve_count == 4 and len(ends) == 8 and ends[4:] == [-x for x in reversed(ends[:4])], (layer.curve_count, ends)

# A hole erased in the middle of a filled shape only one side has (drawn before Mirror X was on): its edge isn't new artwork for
# the other side.
for pair in (False, True):
    ops.wm.read_homefile(confirmed="1")
    layer = layers.active
    if pair:
        layer.name = "Arm_L"
        ops.layer.new()
        layers.active.name = "Arm_R"
        layers.active = layer = next(l for l in layers.all() if l.name == "Arm_L")
    layer.add_curve([(0.2, -0.3), (0.8, -0.3), (0.8, 0.3), (0.2, 0.3)], closed=True, fill=True)
    assert ops.mesh.select_all() == {"FINISHED"} and ops.mesh.translate(move_x="0.001") == {"FINISHED"}
    assert ops.layer.mirror_x_set(on="1") == {"FINISHED"}
    ops.mesh.select_none()
    ops.draw.preset_load(name="Stroke Eraser")
    wm.set_draw(line_width=0.06, erase="BOTH", stabilize_window=0)
    assert ops.draw.stroke(samples="0.4,0,1,0;0.5,0,1,.1;0.6,0,1,.2", pixel=1 / 540) == {"FINISHED"}
    assert layer.curve_count == 2 and all(p[0] > 0 for p in layer.points), [tuple(p[:2]) for p in layer.points]
    assert not pair or not next(l for l in layers.all() if l.name == "Arm_R").points, "nothing drawn on the other side"

# --- Two points almost on top of each other: each moves its own image
ops.wm.read_homefile(confirmed="1")
layer = layers.active
layer.add_curve([(0.3, 0.0), (0.5, 0.2), (0.50002, 0.2), (0.7, 0.0)])
layer.add_curve([(-0.3, 0.0), (-0.5, 0.2), (-0.50002, 0.2), (-0.7, 0.0)])
assert ops.layer.mirror_x_set(on="1") == {"FINISHED"}
ops.mesh.select_none()
layer.select_points([0, 1, 2, 3])
assert ops.mesh.translate(move_x="0.1", move_y="0.15") == {"FINISHED"}
now = [tuple(p[:2]) for p in layer.points]
assert all(math.dist((-a[0], a[1]), b) < 1e-5 for a, b in zip(now[:4], now[4:])), now

print("mirror_draw: ok")
