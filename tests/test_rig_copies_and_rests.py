"""Bones copied, let go of a parent's turn, applied as rest and pasted: bones duplicated together follow each other and are
all that moves, Keep Animation holds under a flipped or stretched parent, a drawing attached whole keeps its look when a
stretched bone's pose becomes its rest, and a pasted pose stands as copied where an IK End holds a leg.

Run with:  OpenAnimate --background --python tests/test_rig_copies_and_rests.py
"""

import math
import os
import tempfile

import oanim
from oanim import _oanim

ops, wm = oanim.ops, oanim.wm
FIN, NO = {"FINISHED"}, {"CANCELLED"}
DIR = tempfile.mkdtemp()


def fresh():
    global doc, layers
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc, layers = oanim.data.document, oanim.data.layers
    doc.auto_key, doc.auto_freeze_keys, doc.frame_current = True, False, 0


def reopen():
    path = os.path.join(DIR, "again.oanim")
    assert ops.wm.save_copy(filepath=path) == FIN and ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN


def go(frame):
    doc.frame_current = frame


def timeline(name=""):
    if name != (doc.action or ""):
        assert ops.anim.action_set(name=name, layer=str(layers["Rig"].id)) == FIN


def bone(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]),
                                 tail_y=repr(tail[1]), parent=parent) == FIN
    ops.armature.select_none()


def rig():
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    return layers["Rig"]


def angle(name):
    return next(b for b in layers["Rig"].bones if b["name"] == name)["angle"]


def turn(name, by):
    layers["Rig"].bone_set(name, angle=angle(name) + by)


def tail(name):
    return next(b for b in layers["Rig"].bones if b["name"] == name)["tail"]


def into_rig(name):
    if layers[name].parent is None:
        assert ops.layer.move_to_group(group=str(layers["Rig"].id)) == FIN
    return layers[name]


def drawing(name, points):
    layers.active = layers["Rig"]
    assert ops.layer.new() == FIN
    layers.active.name = name
    layers.active.add_curve(points, closed=True, fill=True)
    return into_rig(name)


def new_action(name="Act", **kw):
    layers.active = layers["Rig"]
    layers["Rig"].select_bone("B")
    assert ops.anim.action_new(name=name, **kw) == FIN


def box(x, y, w=0.4):
    return [(x, y), (x + w, y), (x + w, y + w), (x, y + w)]


def near(a, b, off=2e-3):
    return all(abs(p - q) < off for p, q in zip(a, b))


# --- Duplicate Bones: what the copies follow is the copy, where that was copied too ----------------------------------------
fresh()
rig()
bone("Hold", (2, -2), (2.4, -2))
bone("Thigh", (0.15, 0), (0.25, -1))
bone("Calf", (0.25, -1), (0.2, -2), "Thigh")
bone("Foot", (0.2, -2), (0.5, -2.05), "Calf")
bone("Follower", (-1, 0), (-1, 1))
assert ops.armature.ik_end_add(bone="Foot") == FIN
assert ops.armature.ik_pin_set(bone="Foot", type="IK_END", to="Hold") == FIN
assert ops.armature.constraint_add(bone="Follower", type="COPY_ROTATION") == FIN
layers["Rig"].bone_constraint_set("Follower", 0, target="Hold")
reopen()
for picked, foot, follower in ((None, "Hold.001", "Hold.001"), (("Foot", "Follower"), "Hold", "Hold")):
    layers.active = layers["Rig"]
    if picked is None:
        ops.armature.select_all()
        for b in layers["Rig"].bones:
            assert "." not in b["name"]
    else:
        ops.armature.select_none()
        for i, name in enumerate(picked):
            layers["Rig"].select_bone(name, extend=i > 0)
    had = {b["name"] for b in layers["Rig"].bones}
    assert ops.armature.duplicate_move(move_x="3", move_y="0") == FIN
    new = {b["name"] for b in layers["Rig"].bones} - had
    made = lambda stem: next(n for n in new if n.startswith(stem))
    assert layers["Rig"].bone_constraints(made("Foot"))[0]["pin"] == foot, picked
    assert layers["Rig"].bone_constraints(made("Follower"))[0]["target"] == follower, picked
    assert layers["Rig"].bone_constraints("Foot")[0]["pin"] == "Hold"

# --- Duplicate and Extrude with bones picked in a bone group inside too, and points beside them: only what's new moves --------
def heads():
    out = {b["name"]: tuple(round(v, 4) for v in (*b["head"], *b["tail"])) for l in ("Rig", "Head") for b in layers[l].bones}
    out["Art"] = tuple(round(v, 4) for p in layers["Art"].points for v in p[:2])
    return out


for inside_active in (False, True):
    for how in ("duplicate", "extrude"):
        fresh()
        rig()
        bone("Chest", (0, 0), (0, 1))
        bone("Arm", (0, 1), (1, 1), "Chest")
        ops.layer.select_none()
        assert ops.layer.new_bone() == FIN
        layers.active.name = "Head"
        assert ops.layer.move_to_group(group=str(layers["Rig"].id)) == FIN
        layers.active = layers["Head"]
        bone("Neck", (0, 1), (0, 1.4))
        bone("Skull", (0, 1.4), (0, 2), "Neck")
        ops.layer.new()
        layers.active.name = "Art"
        assert ops.layer.move_to_group(group=str(layers["Rig"].id)) == FIN
        layers["Art"].add_curve([(1, 0), (2, 0), (2, 1)])
        layers["Art"].edit_with_bones = True
        layers["Art"].select_points(range(3))
        layers.active = layers["Head" if inside_active else "Rig"]
        ops.armature.select_none()
        for l, name in (("Rig", "Arm"), ("Head", "Skull")):
            layers[l].select_bone(name)
        layers["Art"].select_points(range(3))
        assert [b["name"] for b in layers["Head"].bones if b["selected"]] == ["Skull"]
        was = heads()
        if how == "duplicate":
            assert ops.armature.duplicate_move(move_x="4", keyframes="1") == FIN
        else:
            assert ops.armature.extrude() == FIN
            assert ops.armature.translate(move_x="0", move_y="4", posing="0") == FIN
        now = heads()
        new = sorted(set(now) - set(was))
        # (Duplicate takes the bones picked in the bone groups inside the one worked in too, Extrude its own alone.)
        made = ["Skull"] if inside_active else ["Arm", "Skull"] if how == "duplicate" else ["Arm"]
        assert [n.split(".")[0] for n in new] == made, (how, new)
        assert {n: now[n] for n in was} == was, (how, inside_active, {n: (was[n], now[n]) for n in was if now[n] != was[n]})
        picked = [b["name"] for l in ("Rig", "Head") for b in layers[l].bones if b["selected"] or b["select_tail"]]
        assert sorted(picked) == new, (how, picked)

# --- Keep Animation: a bone let go of its parent's turn, the parent flipped or stretched on frame 0 -------------------------
for scale in ((1, 1), (-1, 1), (1, -1), (2.5, 1)):
    fresh()
    rig()
    bone("Root", (0, -1), (0, 0))
    bone("Arm", (0, 0), (0.4, 0.5), "Root")
    layers["Rig"].bone_set("Root", scale=scale)
    for frame, by in ((8, 0.3), (16, -0.4)):
        go(frame)
        turn("Root", by)
        ops.armature.select_all()
        assert ops.anim.keyframe_insert() == FIN
    go(0)
    reopen()

    def tips():
        out = []
        for f in (0, 8, 16):
            go(f)
            out.append(tail("Arm"))
        go(0)
        return out

    was = tips()
    layers.active = layers["Rig"]
    assert ops.armature.bone_relations_set(bone="Arm", keep_animation="1", inherit_rotation="0") == FIN
    off = max(math.dist(a, b) for a, b in zip(was, tips()))
    assert off < 2e-3, (scale, off)

# --- Apply Pose as Rest: a drawing attached as a whole layer under a stretched bone -----------------------------------------
fresh()
rig()
bone("Root", (0, 0), (0, 1))
bone("Arm", (0, 1), (1, 1), "Root")
drawing("Art", box(0.2, 1))
layers.active = layers["Art"]
assert ops.layer.parent_bone_set(bone="Arm", deform="LAYER") == FIN
layers["Rig"].bone_set("Root", scale=(1.3, 1))
for frame, by in ((10, 0.5), (20, -0.9)):
    go(frame)
    turn("Arm", by)
    layers.active = layers["Rig"]
    ops.armature.select_all()
    assert ops.anim.keyframe_insert() == FIN
go(0)
reopen()


def shown():
    out = []
    for f in (10, 20):
        go(f)
        out += [p[:2] for p in layers["Art"].shown()[0]]
    return out


was = shown()
go(10)
layers.active = layers["Rig"]
assert ops.armature.apply_pose_as_rest(keep_animation="1") == FIN
off = max(math.dist(a, b) for a, b in zip(was, shown()))
assert off < 2e-3, off

# --- Paste Pose: a bone of a held leg already as copied gets its key --------------------------------------------------------
fresh()
rig()
bone("Mat", (2, -2), (2.4, -2))
bone("Hip", (0, 0), (0, 0.4))
bone("Thigh", (0.15, 0), (0.25, -1), "Hip")
bone("Calf", (0.25, -1), (0.2, -2), "Thigh")
bone("Foot", (0.2, -2), (0.5, -2.05), "Calf")
assert ops.armature.ik_base_add(bone="Hip") == FIN and ops.armature.ik_end_add(bone="Foot") == FIN
assert ops.armature.ik_pin_set(bone="Foot", type="IK_END", to="Mat") == FIN
reopen()
go(8)
layers["Rig"].bone_set("Hip", position=(-0.02, -0.11))
turn("Mat", 0.04)
layers.active = layers["Rig"]
assert ops.armature.ik_drag(bone="Foot", type="IK_END", x="0.46", y="-1.5") == FIN
go(16)
layers["Rig"].bone_set("Hip", position=(-0.14, -0.16))
turn("Hip", -0.16)
turn("Mat", -0.28)
go(0)
reopen()
go(8)
layers.active = layers["Rig"]
ops.armature.select_all()
was = {b["name"]: b["head"] for b in layers["Rig"].bones}
assert ops.pose.copy() == FIN
go(16)
ops.armature.select_all()
assert ops.pose.paste(paste_as="KEYS") == FIN
for name in ("Thigh", "Calf"):
    assert 16 in [k["frame"] for k in layers["Rig"].keyframes('bones["%s"].angle' % name)], name
go(0)
go(16)
for b in layers["Rig"].bones:
    assert math.dist(b["head"], was[b["name"]]) < 2e-3, (b["name"], b["head"], was[b["name"]])
print("rig copies and rests: ok")
