"""Edit Frame 0 on another frame: what is drawn or changed there is stored in frame 0's artwork, so it shows on every frame,
and shows on this frame where it was put, whatever bends the drawing there.

Run with:  OpenAnimate --background --python tests/test_edit_frame_zero.py
"""

import math

import oanim

ops, wm = oanim.ops, oanim.wm
HALF_PIXEL = 1.0 / 1080.0


def fresh():
    global doc, layers
    assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
    doc, layers = oanim.data.document, oanim.data.layers
    doc.auto_freeze_keys = False
    doc.auto_key = True
    doc.frame_current = 0


def near(a, b, eps=1e-4):
    return abs(a[0] - b[0]) < eps and abs(a[1] - b[1]) < eps


def go(frame):
    doc.frame_current = frame


def zero(frame):
    """To `frame`, in Edit Frame 0."""
    go(frame)
    wm.set_edit_mode("EDIT_FRAME_0")


def path(u):
    return (-0.3 + 0.6 * u, 0.1 * math.sin(5 * u))


def stroke(path=path, shift=(0.0, 0.0)):
    rows = []
    for i in range(60):
        x, y = path(i / 59)
        rows.append("%f,%f,0.6,%f" % (x + shift[0], y + shift[1], i / 120))
    return ops.draw.stroke(samples=";".join(rows), pixel=2.0 / 1080)


def off(shown, wanted):
    """How far the worst of `wanted` is from the nearest of `shown`."""
    return max(min(math.dist(a[:2], b[:2]) for b in shown) for a in wanted)


# What the stroke makes on a drawing nothing moves.
fresh()
ops.draw.preset_load(name="Ink")
assert stroke() == {'FINISHED'}
plain = [tuple(p) for p in layers.active.points]
plain_outline = [tuple(p) for p in layers.active.evaluated_outline(0)[0]]
assert len(plain) >= 3

# --- With nothing bending it, a stroke is on every frame -----------------------------------------------------------
fresh()
art = layers.active
art.add_curve([(0.0, 0.5), (1.0, 0.5)])
ops.mesh.select_all()
go(20)
assert ops.mesh.translate(move_x="0", move_y="0.25") == {'FINISHED'}
assert stroke() == {'CANCELLED'}, "Pose draws nothing"
zero(20)
before = art.points
assert stroke() == {'FINISHED'}
assert doc.frame_current == 20 and wm.edit_mode() == "EDIT_FRAME_0"
assert all(near(a, b) for a, b in zip(art.points[:2], before)), ("the rest keeps its pose", art.points[:2], before)
assert all(near(a, b) for a, b in zip(art.points[2:], plain)), (art.points, plain)
for frame in (0, 5, 40):
    go(frame)
    assert all(near(a, b) for a, b in zip(art.points[2:], plain)), frame
assert near(art.points[0], (0, 0.75))
go(0)
assert near(art.points[0], (0, 0.5)), art.points[0]
ops.ed.undo()
assert art.curve_count == 1 and doc.frame_current == 20 and wm.edit_mode() == "EDIT_FRAME_0", (doc.frame_current, wm.edit_mode())
ops.ed.redo()
assert art.curve_count == 2

# --- A moved point moves on every frame, its keys the same change ----------------------------------------------------
zero(20)
ops.mesh.select_none()
art.select_points([0])
keys = len(art.keyframes("points[0].pos"))
assert ops.mesh.translate(move_x="0.5", move_y="0") == {'FINISHED'}
assert near(art.points[0], (0.5, 0.75)) and len(art.keyframes("points[0].pos")) == keys
go(40)
assert near(art.points[0], (0.5, 0.75))
go(0)
assert near(art.points[0], (0.5, 0.5)), art.points[0]

# --- A layer's place: every key moves with it, one unkeyed too -------------------------------------------------------
fresh()
art = layers.active
art.add_curve([(0.0, 0.0), (1.0, 0.0)])
go(10)
art.location_x = 1.0
go(30)
art.location_x = 3.0
zero(10)
art.location_x = 1.5
ops.mesh.select_all()
go(30)
assert abs(art.location_x - 3.5) < 1e-4, art.location_x
go(0)
assert abs(art.location_x - 0.5) < 1e-4, art.location_x

# --- A layer moved there: a fill goes where it is clicked, not where the layer is on frame 0 ---------------------------
fresh()
art = layers.active
art.add_curve([(-0.2, -0.2), (0.2, -0.2), (0.2, 0.2), (-0.2, 0.2)], closed=True)
go(20)
art.location_x = 0.6
ops.mesh.select_none()
zero(20)
u = 2.0 / 1080
shapes = len(art.shapes)
assert ops.draw.fill_bucket(x=str(int(0.7 / u + 960)), y="540") == {'FINISHED'}
assert len(art.shapes) == shapes + 1, art.shapes
assert all(abs(x) < 0.25 and abs(y) < 0.25 for x, y, _ in art.points), art.points

# --- Under bones: exactly where it was drawn -------------------------------------------------------------------------


def rigged():
    fresh()
    global rig, art
    ops.layer.new_bone()
    rig = layers.active
    ops.armature.bone_add(name="arm", head_x="-0.5", head_y="0", tail_x="0", tail_y="0", parent="")
    ops.armature.bone_add(name="hand", head_x="0", head_y="0", tail_x="0.5", tail_y="0", parent="arm")
    ops.layer.new()
    art = layers.active
    ops.layer.move_to_group(group=str(rig.id))
    art.add_curve([(-0.5, 0.0), (-0.25, 0.05), (0.0, 0.0), (0.25, 0.05), (0.5, 0.0)])
    assert ops.layer.parent_bone_set(bone="hand") == {'FINISHED'}
    ops.draw.preset_load(name="Ink")


rigged()
layers.active = rig
go(20)
rig.bone_set("arm", angle=0.4)
rig.bone_set("hand", angle=0.9)
ops.armature.select_none()
layers.active = art
before = art.evaluated()[0]
zero(20)
assert stroke() == {'FINISHED'}
shown = art.evaluated()[0]
assert all(near(a, b) for a, b in zip(shown, before)), "what was there stays"
assert off(shown[5:], plain) < 1e-4, off(shown[5:], plain)
assert not any(art.keyframes("points[%d].pos" % i) for i in range(5, art.point_count)), "no key made for it"
go(0)
rest = [tuple(p) for p in art.points]
assert off(rest[5:], plain) > 0.02, "at rest it lies elsewhere"
go(20)
assert off(art.evaluated()[0][5:], plain) < 1e-4

# Bones aren't artwork: they stay, and it says so.
layers.active = rig
zero(20)
rig.bone_set("arm", angle=0.1)
ops.armature.select_none()
assert abs(next(b for b in rig.bones if b["name"] == "arm")["angle"] - 0.4) < 1e-5

# --- Under each deform: within half a pixel ---------------------------------------------------------------------------


def caged(**settings):
    global art, cage
    fresh()
    art = layers.active
    art.add_curve([(-0.5, 0.3), (0.5, 0.3)])
    ops.layer.new()
    cage = layers.active
    cage.name = "Cage"
    assert cage.add_primitive("BOX", [(-0.8, -0.6), (0.8, 0.6)])
    layers.active = art
    assert ops.object.modifier_add(type="CAGE_DEFORM") == {'FINISHED'}
    art.modifier_set(0, **settings)
    art.modifier_set(0, layer="Cage", shape=cage.shapes[0][0])
    ops.draw.preset_load(name="Ink")
    layers.active = cage
    go(20)


def pose_cage(way):
    for i, p in enumerate(cage.points):
        cage.set_point(i, way(p))
    ops.mesh.select_none()
    layers.active = art


for method in ("MEAN_VALUE", "OUTLINE", "ENVELOPE"):
    caged(cage_method=method)
    # (Envelope carries each place with the side nearest to it, so a cage that spreads leaves nothing in its middle: near a side.)
    up = 0.35 if method == "ENVELOPE" else 0.0
    wanted, wanted_outline = ([(p[0], p[1] + up) for p in line] for line in (plain, plain_outline))
    pose_cage(lambda p: (p[0] * (1.3 if p[1] > 0 else 0.7) + 0.2 * p[1], p[1] * 1.2 + 0.1 * p[0]))
    before = art.evaluated()[0]
    zero(20)
    assert stroke(shift=(0.0, up)) == {'FINISHED'}, method
    shown = art.evaluated()[0]
    worst = off(shown, wanted)
    print(method, "off by", worst * 540, "pixels")
    assert worst < HALF_PIXEL, (method, worst)
    assert off(shown, before) < 1e-4, method
    line = [p for p in art.evaluated_outline(1)[0]]
    print(method, "between its points", off(line, wanted_outline) * 540)
    assert off(line, wanted_outline) < 0.01, (method, off(line, wanted_outline))
    # A point moved there shows where it was put.
    ops.mesh.select_none()
    zero(20)
    art.place_point(0, (-0.4, 0.45))
    ops.mesh.select_none()
    assert off(art.evaluated()[0], [(-0.4, 0.45)]) < HALF_PIXEL, method
    assert not art.keyframes("points[0].pos"), method

# --- Refused where nothing at rest shows there -----------------------------------------------------------------------
for method, way in (("MEAN_VALUE", lambda p: (p[0] * 0.001, p[1])), ("ENVELOPE", lambda p: (p[0] * 1.6, p[1] * 1.6))):
    caged(cage_method=method)
    pose_cage(way)
    zero(20)
    points = art.points
    assert stroke() == {'CANCELLED'}, method
    assert art.points == points and doc.frame_current == 20 and wm.edit_mode() == "EDIT_FRAME_0", method

# --- Other artwork operators, deletes and shapes ----------------------------------------------------------------------
rigged()
layers.active = rig
go(20)
rig.bone_set("arm", angle=0.4)
ops.armature.select_none()
layers.active = art
zero(20)
assert ops.mesh.primitive_box_add(x="0", y="0.3", width="0.4", height="0.2") == {'FINISHED'}
corners = [(-0.2, 0.2), (0.2, 0.2), (0.2, 0.4), (-0.2, 0.4)]
assert off(art.evaluated()[0][5:], corners) < 1e-4
kept = art.evaluated()[0][:5]
assert ops.mesh.delete_points() == {'FINISHED'}
assert art.point_count == 5 and all(near(a, b) for a, b in zip(art.evaluated()[0], kept))

# --- A raster stroke lies where it was painted ------------------------------------------------------------------------
fresh()
assert ops.layer.new_raster() == {'FINISHED'}
art = layers.active
go(20)
art.location_x = 0.5
ops.draw.preset_load(name="Ink")
assert stroke(shift=(-0.5, 0.0)) == {'CANCELLED'}
zero(20)
assert stroke(lambda u: (-0.3 + 0.6 * u, 0.0)) == {'FINISHED'}
place = art.raster_pixel(0.0, 0.0)
assert place[3] > 0.5 or art.raster_pixel(-0.5, 0.0)[3] > 0.5, place
go(0)
assert art.location_x == 0.0 and art.raster_pixel(0.0, 0.0) == place

# --- Shapes pasted with their keys show where the ones copied do, on every frame, as in Pose; without, as copied on this one -------
for keyed in ("1", "0"):
    for mode in ("POSE", "EDIT_FRAME_0"):
        fresh()
        art = layers.active
        art.name = "Source"
        art.add_curve([(.1, .1), (.3, .3), (.6, .1)], closed=False)
        go(10)
        art.select_points([1, 2])
        assert ops.mesh.rotate(angle="25") == {'FINISHED'} and ops.mesh.translate(move_x=".1", move_y="-.08") == {'FINISHED'}
        go(0)
        ops.layer.select_none()
        assert ops.layer.new() == {'FINISHED'}
        layers.active.name = "Copy"
        shown = lambda name: [next(l for l in layers.all() if l.name == name).evaluated_outline(0, 24)[0] for doc.frame_current in (0, 10)]
        want = shown("Source")
        go(10)
        layers.active = next(l for l in layers.all() if l.name == "Source")
        wm.set_edit_mode(mode)
        ops.mesh.select_all()
        assert ops.mesh.copy() == {'FINISHED'}
        layers.active = next(l for l in layers.all() if l.name == "Copy")
        wm.set_edit_mode(mode)
        assert ops.mesh.paste(keyframes=keyed) == {'FINISHED'}
        got = shown("Copy")
        off = [max(math.dist(p[:2], q[:2]) for p, q in zip(a, b)) for a, b in zip(want, got)]
        assert off[1] < 1e-3 and (keyed == "0" or off[0] < 1e-3), (keyed, mode, off)

# --- It ends with the frame or the layer ------------------------------------------------------------------------------
fresh()
art = layers.active
ops.layer.new()
zero(20)
assert wm.edit_mode() == "EDIT_FRAME_0"
go(21)
assert wm.edit_mode() == "POSE"
zero(20)
layers.active = art
assert wm.edit_mode() == "POSE"
print("edit frame 0: ok")
