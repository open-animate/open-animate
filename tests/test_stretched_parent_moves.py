"""A bone on a parent stretched along its length (Keep End Distance): moves, drags and the Transform Bones box put it where
they say, and one left alone stays where it was."""
import json
import math
import os
import tempfile
import zipfile

import oanim

ops, wm = oanim.ops, oanim.wm


def new():
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.auto_key, doc.auto_freeze_keys = True, False
    return doc, oanim.data.layers


def bones():
    return {b["name"]: (b["head"], b["tail"]) for b in oanim.data.layers.active.bones}


def add(name, head, tail, parent=""):
    ops.armature.bone_add(name=name, head_x=head[0], head_y=head[1], tail_x=tail[0], tail_y=tail[1], parent=parent)


def pick(*names):
    ops.armature.select_none()
    for i, n in enumerate(names):
        oanim.data.layers.active.select_bone(n, extend=i > 0)


KIDS = ("c0", "c1", "c2", "c3")


def scene():
    doc, layers = new()
    ops.layer.new_bone()
    add("a", (0, 0), (0, 1))
    for k, y in enumerate((0.2, 0.8, 1.4, -0.3)):
        add("c%d" % k, (0.3, y), (0.3, y + 0.4), "a")
    doc.frame_current = 12
    layers.active.bone_set("a", scale=(1, 2))
    return doc


def moved_by(dx, dy, names, fn):
    was = bones()
    assert fn() == {'FINISHED'}
    now = bones()
    for n in names:
        for w, g in zip(was[n], now[n]):
            assert math.dist((w[0] + dx, w[1] + dy), g) < 1e-4, (n, (w[0] + dx, w[1] + dy), g)


# --- G, the box and a drag on the head move a child by what they say, near either end of it.
for n in KIDS:
    scene()
    pick(n)
    moved_by(0.1, 0.25, [n], lambda: ops.armature.translate(move_x=0.1, move_y=0.25))
    scene()
    pick(n)
    moved_by(0.1, 0.25, [n], lambda: ops.armature.transform(move_x=0.1, move_y=0.25))
    scene()
    pick(n)
    h = bones()[n][0]
    moved_by(0.1, 0.25, [n], lambda: ops.armature.bone_drag(bone=n, part="HEAD", x=h[0], y=h[1], to_x=h[0] + 0.1,
                                                            to_y=h[1] + 0.25))

# --- Without Children: they stay where they are as it moves, grows and turns.
for fn in (lambda: ops.armature.translate(move_x=0.1, move_y=0.25, without_children=1),
           lambda: ops.armature.resize(scale=1.5, axis=2, without_children=1),
           lambda: ops.armature.rotate(angle=30, without_children=1)):
    scene()
    pick("a")
    moved_by(0, 0, KIDS, fn)

# --- A child moved past the parent's middle goes on with the mouse: its nearer end is where it rests.
doc = scene()
pick("c0")
for k in range(8):
    moved_by(0, 0.2, ["c0"], lambda: ops.armature.translate(move_x=0, move_y=0.2))

# --- A posed frame's cage: a child that isn't connected lands on it too.
doc, layers = new()
ops.layer.new_bone()
add("root", (0, 0), (0.3, 1))
add("free", (-1, 1), (-1, 2), "root")
doc.frame_current = 12
ops.armature.select_all()
lo, hi = (-1.2, -0.2), (0.5, 2.2)
nodes = [lo, (hi[0], lo[1]), (lo[0] + 0.6, hi[1]), (hi[0] + 0.6, hi[1])]


def mapped(p):
    u, v = (p[0] - lo[0]) / (hi[0] - lo[0]), (p[1] - lo[1]) / (hi[1] - lo[1])
    return tuple((1 - u) * (1 - v) * nodes[0][k] + u * (1 - v) * nodes[1][k] + (1 - u) * v * nodes[2][k] +
                 u * v * nodes[3][k] for k in (0, 1))


was = bones()
assert ops.armature.cage_transform(lo_x=lo[0], lo_y=lo[1], hi_x=hi[0], hi_y=hi[1], cells=1,
                                   nodes=" ".join("%r %r" % q for q in nodes)) == {'FINISHED'}
for n, ends in bones().items():
    for w, g in zip(was[n], ends):
        assert math.dist(mapped(w), g) < 1e-3, (n, mapped(w), g)

# --- Copy Location on a stretched parent's child reaches its target.
doc = scene()
doc.frame_current = 0
add("goal", (2, 1.5), (2, 2))
doc.frame_current = 12
assert ops.armature.constraint_add(type="COPY_POSITION", bone="c0") == {'FINISHED'}
oanim.data.layers.active.bone_constraint_set("c0", 0, target="goal")
h = bones()["c0"][0]
assert math.dist(h, (2, 1.5)) < 1e-3, h

# --- A cage, or the box, dragged back to where it was writes nothing.
for op in (lambda: ops.armature.cage_transform(lo_x=0, lo_y=0, hi_x=2, hi_y=2, cells=1, nodes="0 0 2 0 0 2 2 2"),
           lambda: ops.armature.transform(angle=0)):
    doc, layers = new()
    ops.layer.new_bone()
    add("a", (0, 0), (1, 0))
    add("b", (1, 0), (2, 1), "a")
    ops.armature.select_all()
    doc.frame_current = 10
    was = [(b["position"], b["angle"], b["scale"]) for b in layers.active.bones]
    assert op() == {'FINISHED'}
    assert [(b["position"], b["angle"], b["scale"]) for b in layers.active.bones] == was
    doc.frame_current = 20
    assert not layers.active.keyframes('bones["b"].scale')

# --- A dot of its motion path dragged puts it there.
for n in ("c0", "c1"):
    doc = scene()
    pick(n)
    assert ops.armature.translate(move_x=0.2, move_y=0.3) == {'FINISHED'}
    h = bones()[n][0]
    assert ops.anim.motion_path_move(layer=str(oanim.data.layers.active.id), bone=n, head="1", frame=12, x=h[0] + 0.15,
                                     y=h[1] + 0.2) == {'FINISHED'}
    assert math.dist(bones()[n][0], (h[0] + 0.15, h[1] + 0.2)) < 1e-4, (n, h, bones()[n][0])

# --- Dynamics baked to keys plays as it did, with a Position spring too.
for springs in ({}, {"position_spring": {"enabled": True}},
                {"position_spring": {"enabled": True}, "scale_spring": {"enabled": True}}):
    doc = scene()
    doc.frame_current = 0
    pick("c0")
    assert ops.armature.constraint_add(type="DYNAMICS", bone="c0") == {'FINISHED'}
    oanim.data.layers.active.bone_constraint_set("c0", 0, **springs)
    doc.frame_current = 6
    oanim.data.layers.active.bone_set("a", position=(0.5, 0))
    doc.frame_start, doc.frame_end = 1, 20
    was = {}
    for f in range(1, 21):
        doc.frame_current = f
        was[f] = bones()["c0"]
    assert ops.armature.dynamics_bake() == {'FINISHED'}
    for f in range(1, 21):
        doc.frame_current = f
        for w, g in zip(was[f], bones()["c0"]):
            assert math.dist(w, g) < 1e-3, (springs, f, w, g)

# --- Bone Follows Selection: the bone goes where the drawing does, under a parent stretched, turned or mirrored.
for kind in ("stretched", "turned", "mirrored"):
    doc, layers = new()
    ops.layer.new_bone()
    rig = layers.active
    add("a", (0, 0), (0, 1))
    add("b", (0.3, 0.8), (0.3, 1.2), "a")
    add("kid", (0.3, 1.2), (0.6, 1.2), "b")
    ops.layer.new()
    l = layers.active
    ops.layer.move_to_group(group=str(rig.id))
    l = next(x for x in layers.all() if x.id == l.id)
    ring = [(0.3 + 0.1 * math.cos(k), 1 + 0.1 * math.sin(k)) for k in (0, 1, 2.5, 4)]
    l.add_curve(ring)
    layers.active = l
    ops.layer.parent_bone_set(bone="b")
    l = next(x for x in layers.all() if x.id == l.id)
    layers.active = rig
    if kind == "turned":
        assert ops.armature.bone_relations_set(bone="b", inherit_rotation=0) == {'FINISHED'}
        assert ops.armature.bone_relations_set(bone="kid", inherit_rotation=0) == {'FINISHED'}
    doc.frame_current = 10
    a = next(b for b in rig.bones if b["name"] == "a")
    rig.bone_set("a", **{"stretched": {"scale": (1, 2)}, "turned": {"angle": a["angle"] + 0.7},
                         "mirrored": {"scale": (-1, 1)}}[kind])
    for i, p in enumerate(l.shown()[0]):
        c, s = math.cos(0.3), math.sin(0.3)
        l.place_point(i, (c * p[0] - s * p[1] + 0.2, s * p[0] + c * p[1] + 0.1))
    doc.frame_current = 11
    doc.frame_current = 10
    was = l.shown()[0]
    kid = next((b["head"], b["tail"]) for b in rig.bones if b["name"] == "kid")
    layers.active = l
    ops.mesh.select_none()
    assert ops.layer.bone_follow_selection(fit="TURN", move_children="0") == {'FINISHED'}
    assert max(math.dist(p, q) for p, q in zip(was, l.shown()[0])) < 1e-4, kind
    now = {b["name"]: b for b in rig.bones}
    assert all(math.dist(kid[k], now["kid"][e]) < 1e-4 for k, e in enumerate(("head", "tail"))), (kind, kid, now["kid"])
    # Where the best turn of the resting drawing onto it takes the resting bone.
    mid = [[sum(p[k] for p in ps) / len(ps) for k in (0, 1)] for ps in (ring, was)]
    d = c = 0
    for p, q in zip(ring, was):
        x, y, u, v = p[0] - mid[0][0], p[1] - mid[0][1], q[0] - mid[1][0], q[1] - mid[1][1]
        d, c = d + x * u + y * v, c + x * v - y * u
    turn = math.atan2(c, d)
    for e, rest in (("head", (0.3, 0.8)), ("tail", (0.3, 1.2))):
        x, y = rest[0] - mid[0][0], rest[1] - mid[0][1]
        want = (mid[1][0] + x * math.cos(turn) - y * math.sin(turn), mid[1][1] + x * math.sin(turn) + y * math.cos(turn))
        assert math.dist(now["b"][e], want) < 1e-3, (kind, e, want, now["b"][e])
