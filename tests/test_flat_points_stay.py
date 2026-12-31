"""On a frame where a drawing is edge-on (its layer's, its group's or its bone's size goes from 1 to -1 across) points moved,
turned, sized, warped or sculpted in Pose stay as they are: they all went to the layer's middle, keyed there. It says so,
and makes no key and no undo step. So it is in an action and in the pose on frame 0. Points beside them that aren't flat
still move, nearly flat ones do as always, and values given to flat points as they are stored are kept.

Run with:  OpenAnimate --background --python tests/test_flat_points_stay.py
"""

import math

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
DONE, STOPPED = {'FINISHED'}, {'CANCELLED'}
PLACES = [(-0.4 + 0.13 * k, 0.1 * (k % 2) + 0.05) for k in range(6)]
FRAMES = (0, 3, 5, 7, 10)


def pick(*names):
    ops.layer.select_none()
    layers.active = layers[names[0]]
    for name in names:
        layers[name].selected = True
    return layers[names[0]]


def go(frame, mode="POSE"):
    doc.frame_current = frame
    wm.set_edit_mode(mode)


def fresh():
    ops.wm.read_homefile(confirmed="1")
    doc.auto_key = True
    go(0, "EDIT")


def draw(name="Art", places=PLACES):
    ops.layer.select_none()
    ops.layer.new()
    layers.active.name = name
    if places:
        layers.active.add_curve(places, fill=False)
    return layers[name]


OVER = ((0, 1.0), (10, -1.0))


def turned_over(set_size):
    """`set_size` from 1 to -1, 0 on frame 5 (or by what OVER is)."""
    for frame, size in OVER:
        go(frame, "POSE" if frame else "EDIT")
        set_size(size)
        for layer in layers.all():
            layer.keyframe_insert("scale")


def by_layer():
    draw()
    turned_over(lambda x: setattr(layers["Art"], "scale_x", x))


def by_group():
    draw()
    pick("Art")
    assert ops.layer.group() == DONE
    layers.active.name = "Group"
    turned_over(lambda x: setattr(layers["Group"], "scale_x", x))


def by_bone():
    """Points 0 to 2 on bone A, which stays; the others on bone B, which turns over."""
    ops.layer.new_bone()
    rig = layers.active
    rig.name = "Rig"
    for name, x in (("A", "-0.4"), ("B", "0.2")):
        ops.armature.select_none()
        assert ops.armature.bone_add(name=name, head_x=x, head_y="0", tail_x=x, tail_y="0.4") == DONE
    draw()
    if layers["Art"].parent is None:
        assert ops.layer.move_to_group(group=str(rig.id)) == DONE
    art = pick("Art")
    for bone, points in (("A", (0, 1, 2)), ("B", (3, 4, 5))):
        ops.mesh.select_none()
        art.select_points(list(points))
        rig.select_bone(bone)
        assert ops.weight.assign(weight="1") == DONE, bone
    ops.armature.select_none()
    for frame, size in OVER:
        go(frame, "POSE" if frame else "EDIT")
        rig.bone_set("B", scale=(size, 1.0))


def poses(name="Art"):
    out = {}
    for frame in FRAMES:
        go(frame)
        out[frame] = [tuple(p[:2]) for p in layers[name].points]
    return out


def off(a, b, points=range(6)):
    return max(math.dist(a[f][i], b[f][i]) for f in FRAMES for i in points)


def cage():
    nodes = [(-0.5 + 0.5 * i + 0.04 * ((i + j) % 2), -0.2 + 0.2 * j + 0.03 * (i % 2)) for j in range(3) for i in range(3)]
    return ops.mesh.cage_transform(cells="2", nodes=" ".join("%r %r" % n for n in nodes), lo_x="-.5", lo_y="-.2", hi_x=".5",
                                   hi_y=".2")


MOVES = {"move": lambda: ops.mesh.translate(move_x=".05", move_y=".03"), "turn": lambda: ops.mesh.rotate(angle="20"),
         "size": lambda: ops.mesh.resize(scale_x="1.3", scale_y="1.3"), "warp": cage}


def keys(layer):
    return [len(layer.keyframes("points[%d].pos" % i)) for i in range(layer.point_count)]


def try_on(make, points, frame=5, stays=range(6)):
    """Each move of `points`: those of `stays` are as they were on every frame."""
    for name, move in MOVES.items():
        about = (make.__name__, name, "on", frame)
        fresh()
        make()
        before = poses()
        go(frame)
        art = pick("Art")
        ops.mesh.select_none()
        art.select_points(points)
        steps, had = len(wm.undo_history()[0]), keys(art)
        done = move()
        said = wm.banner_report()[3]
        yield about, done, before, said, steps, had


for make in (by_layer, by_group):
    for about, done, before, said, steps, had in try_on(make, [1, 3, 4]):
        assert done == STOPPED and len(wm.undo_history()[0]) == steps, (about, done)
        assert "Art is squashed flat there: change it on another frame" in said, (about, said)
        assert keys(layers["Art"]) == had == [0] * 6 and off(poses(), before) == 0.0, about

# --- Where rounding leaves the size a hair off 0 (a ten millionth) it is as flat
for OVER, frame in ((((0, 1.0), (3, -0.5)), 2), (((0, 1.0), (3, -2.0)), 1), (((0, 1.0), (7, -6.0)), 1)):
    for make in (by_layer, by_group, by_bone):
        for about, done, before, said, steps, had in try_on(make, [3, 4], frame):
            assert done == STOPPED and len(wm.undo_history()[0]) == steps and keys(layers["Art"]) == had, (OVER, about, done)
            assert "Art is squashed flat there: change it on another frame" in said, (OVER, about, said)
            assert off(poses(), before) == 0.0, (OVER, about)
OVER = ((0, 1.0), (10, -1.0))

# --- By a bone: the points it carries stay, and those beside them move
for about, done, before, said, steps, had in try_on(by_bone, [3, 4]):
    assert done == STOPPED and len(wm.undo_history()[0]) == steps and keys(layers["Art"]) == had, (about, done)
    assert "Art is squashed flat there: change it on another frame" in said, (about, said)
    assert off(poses(), before) == 0.0, about
for about, done, before, said, steps, had in try_on(by_bone, [1, 3, 4]):
    assert done == DONE and "Art is squashed flat there" in said, (about, done, said)
    after = poses()
    # (Turned about the middle of what is picked, all of it.)
    assert off(after, before, (0, 2, 3, 4, 5)) == 0.0 and math.dist(after[5][1], before[5][1]) > 0.005, (about, after[5])

# --- Two drawings, one flat; and the same with that one bent by a cage
for caged in (False, True):
    fresh()
    by_layer()
    if caged:
        go(0, "EDIT")
        draw("Cage", [])
        layers["Cage"].add_curve([(-0.6, -0.1), (0.5, -0.2), (0.4, 0.3), (-0.5, 0.35)], closed=True, fill=True)
        layers["Cage"].set_point(1, (0.6, 0.0))
        pick("Art")
        assert ops.object.modifier_add(type="CAGE_DEFORM") == DONE
        layers["Art"].modifier_set(0, layer="Cage", shape=layers["Cage"].shapes[0][0])
        layers["Cage"].set_point(2, (0.5, 0.5))
    draw("Beside", [(0.0, -0.4), (0.3, -0.3)])
    was = poses()
    go(5)
    pick("Art", "Beside")
    ops.mesh.select_all()
    beside = [tuple(p[:2]) for p in layers["Beside"].points]
    assert ops.mesh.translate(move_x=".05", move_y=".03") == DONE
    assert all(math.dist((x + 0.05, y + 0.03), p[:2]) < 1e-5 for (x, y), p in zip(beside, layers["Beside"].points))
    assert off(poses(), was) == 0.0, (caged, poses()[5], was[5])

# --- Sculpted, where they are a hair off edge-on too
for OVER, frame in ((((0, 1.0), (10, -1.0)), 5), (((0, 1.0), (3, -0.5)), 2), (((0, 1.0), (3, -2.0)), 1), (((0, 1.0), (7, -6.0)), 1)):
    for brush in ("GRAB", "PUSH"):
        fresh()
        by_layer()
        before = poses()
        go(frame)
        pick("Art")
        ops.mesh.select_all()
        steps = len(wm.undo_history()[0])
        ops.sculpt.stroke(brush=brush, path="0.0,0.1;0.05,0.15;0.1,0.2", radius=0.5, strength=1.0)
        assert len(wm.undo_history()[0]) == steps, (OVER, brush, wm.undo_history())
        assert off(poses(), before) == 0.0 and keys(layers["Art"]) == [0] * 6, (OVER, brush, poses()[5])
OVER = ((0, 1.0), (10, -1.0))

# --- In an action
fresh()
by_bone()
pick("Rig")
assert ops.anim.action_new(name="Wave") == DONE
for frame, size in ((0, 1.0), (10, -1.0)):
    go(frame)
    layers["Rig"].bone_set("B", scale=(size, 1.0))
before = poses()
go(5)
pick("Art")
ops.mesh.select_none()
layers["Art"].select_points([3, 4])
had = keys(layers["Art"])
assert ops.mesh.translate(move_x=".05", move_y=".03") == STOPPED
assert off(poses(), before) == 0.0 and keys(layers["Art"]) == had, "in an action"

# --- Nearly flat, points go where they are put
fresh()
draw()
for frame, size in ((0, 1.0), (5, 0.01), (10, -1.0)):
    go(frame, "POSE" if frame else "EDIT")
    layers["Art"].scale_x = size
go(5)
art = pick("Art")
ops.mesh.select_none()
art.select_points([1])
x, y = art.points[1][:2]
assert ops.mesh.translate(move_x="0.001", move_y="0.03") == DONE
assert math.dist(art.points[1][:2], (x + 0.1, y + 0.03)) < 1e-4, (art.points[1][:2], (x, y))

# --- Told what it is as it is stored (a script, a pose pasted), a flat point takes it
fresh()
by_layer()
go(5)
art = pick("Art")
art.set_point(1, (0.2, 0.3))
go(0)
go(5)
assert math.dist(art.points[1][:2], (0.2, 0.3)) < 1e-6, art.points[1]
assert 5 in [k["frame"] for k in art.keyframes("points[1].pos")]

# --- Edit Frame 0 says what it said
fresh()
by_layer()
before = poses()
go(5)
wm.set_edit_mode("EDIT_FRAME_0")
pick("Art")
ops.mesh.select_all()
ops.mesh.translate(move_x=".05", move_y=".03")
assert "Art is squashed flat there: change it on frame 0, or where it lies flatter" in wm.banner_report()[3]
assert off(poses(), before) == 0.0

print("flat points stay: ok")
