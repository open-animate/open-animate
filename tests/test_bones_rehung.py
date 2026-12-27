"""Bones stay where they are as what they hang from changes: given a parent, let go of one, a parent deleted, moved to
another bone group, whatever size or way round each rests; split in pieces while keyed longer; their pose made the rest
where they keep their own angle; the pose on frame 0 kept with Keep Animation; springs baked.

Run with:  OpenAnimate --background --python tests/test_bones_rehung.py
"""

import math
import os
import tempfile

import oanim

ops, wm = oanim.ops, oanim.wm
FIN, NO = {"FINISHED"}, {"CANCELLED"}
DIR = tempfile.mkdtemp()
POSE = -1


def fresh():
    global doc, layers
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc, layers = oanim.data.document, oanim.data.layers
    doc.auto_key, doc.auto_freeze_keys, doc.frame_current = True, False, 0


def reopen():
    path = os.path.join(DIR, "again.oanim")
    assert ops.wm.save_copy(filepath=path) == FIN and ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN


def settle():
    """What Python set is taken in, as saving does."""
    assert ops.wm.save_copy(filepath=os.path.join(DIR, "copy.oanim")) == FIN


def go(frame):
    """To a frame; POSE is frame 0 as it is posed, 0 the rest."""
    doc.frame_current = max(frame, 0)
    if frame <= 0:
        wm.set_edit_mode("POSE" if frame == POSE else "EDIT")


def group(name, inside=None):
    if inside is None:
        ops.layer.select_none()
    else:
        layers.active = layers[inside]
    assert ops.layer.new_bone() == FIN
    layers.active.name = name
    if inside is not None and layers[name].parent is None:
        assert ops.layer.move_to_group(group=str(layers[inside].id)) == FIN
    layers.active = layers[name]


def bone(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]),
                                 tail_y=repr(tail[1]), parent=parent) == FIN
    ops.armature.select_none()


def get(rig, name):
    return next(b for b in layers[rig].bones if b["name"] == name)


def ends(rig, name):
    b = get(rig, name)
    return tuple(c for p in (b["head"], b["tail"]) for c in layers[rig].to_document(p))


def drawing(name, x, y, follow, **kw):
    layers.active = layers["Rig"]
    assert ops.layer.new() == FIN
    layers.active.name = name
    layers.active.add_curve([(x, y), (x + 0.2, y), (x + 0.2, y + 0.2), (x, y + 0.2)], closed=True, fill=True)
    if layers[name].parent is None:
        assert ops.layer.move_to_group(group=str(layers["Rig"].id)) == FIN
    layers.active = layers[name]
    assert ops.layer.parent_bone_set(bone=follow, **kw) == FIN


def shown(name):
    return [c for p in layers[name].shown()[0] for c in p[:2]]


def off(a, b):
    return max(abs(p - q) for p, q in zip(a, b))


def keyed_whole():
    layers.active = layers["Rig"]
    ops.armature.select_all()
    assert ops.anim.keyframe_insert() == FIN


# --- Set Parent, Make Parent, Clear Parent, Delete and Move to Bone Group under a parent sized at rest -------------------
for scale, own in (((1.5, 1.5), None), ((1.2, 0.8), None), ((1.5, 1.5), (1.3, 1.3)), ((1.5, 1.5), (1, -1)), ((1, 1), (.7, 1.3))):
    for how in ("set", "make", "clear", "delete", "move"):
        fresh()
        group("Rig")
        bone("Root", (0, 0), (0, 1))
        bone("Arm", (2, 0), (2.4, 0))
        bone("Hand", (2.4, 0), (2.8, 0), "Arm")
        group("Sub", "Rig")
        bone("Other", (5, 5), (5, 6))
        layers.active = layers["Rig"]
        if how in ("clear", "delete", "move"):
            assert ops.armature.bone_parent_set(bone="Arm", parent="Root") == FIN
        layers["Rig"].bone_set("Root", scale=scale)
        if own:
            layers["Rig"].bone_set("Arm", scale=own)
        reopen()
        layers.active = rig = layers["Rig"]
        was = ends("Rig", "Arm"), ends("Rig", "Hand")
        if how == "set":
            assert ops.armature.bone_parent_set(bone="Arm", parent="Root") == FIN
        elif how == "make":
            rig.select_bone("Arm")
            rig.select_bone("Root", extend=True)
            assert ops.armature.parent_set(type="OFFSET") == FIN
        elif how == "clear":
            rig.select_bone("Arm")
            assert ops.armature.parent_clear(type="CLEAR") == FIN
        elif how == "delete":
            rig.select_bone("Root")
            assert ops.armature.bone_delete() == FIN
        else:
            rig.select_bone("Arm")
            assert ops.armature.move_to_group(target="Sub") == FIN
        now = "Sub" if how == "move" else "Rig"
        for name, place in zip(("Arm", "Hand"), was):
            assert off(ends(now, name), place) < 1e-3, (how, scale, own, name, place, ends(now, name))

# --- Move to Bone Group: a bone sized or flipped at rest keeps its length and its way --------------------------------------
for scale in ((1.3, 1.3), (1, 1.4), (1, -1), (-1, 1)):
    fresh()
    group("Rig")
    bone("Root", (0, 0), (0, 1))
    bone("Arm", (0, 1), (1, 1), "Root")
    bone("Hand", (1, 1), (1.4, 1), "Arm")
    group("Sub", "Rig")
    bone("Other", (5, 5), (5, 6))
    layers["Rig"].bone_set("Arm", scale=scale)
    go(10)
    layers["Rig"].bone_set("Arm", position=(.3, 1.4))
    go(0)
    reopen()
    layers.active = layers["Rig"]
    was = {}
    for frame in (0, 10):
        go(frame)
        was[frame] = ends("Rig", "Arm"), ends("Rig", "Hand")
    assert off(was[0][0], was[10][0]) > .2, was
    go(0)
    layers["Rig"].select_bone("Arm")
    assert ops.armature.move_to_group(target="Sub") == FIN
    # (Keyed to move, it moves as far.)
    for frame in (0, 10):
        go(frame)
        for name, place in zip(("Arm", "Hand"), was[frame]):
            assert off(ends("Sub", name), place) < 1e-3, (scale, frame, name, place, ends("Sub", name))

# --- The bone of a group around gone (deleted, its group left or made plain): what hung from it stays, and what hangs from that --
LOST = {
    "clear the parent": lambda: (layers["Mouth"].select_bone("Jaw"), ops.armature.parent_clear(type="CLEAR"))[1],
    "delete the bone": lambda: (layers["Rig"].select_bone("Skull"), ops.armature.bone_delete())[1],
    "move the group out": lambda: ops.layer.move_to_group(group="0"),
    "move it out on another frame": lambda: (go(10), ops.layer.move_to_group(group="0"))[1],
    "a plain group": lambda: ops.layer.convert_to_group(),
}
HUNG = {"Jaw": "Mouth", "Tooth": "Mouth", "Tip": "Mouth", "Edge": "Lip", "Corner": "Lip"}
for scale in ((1, 1), (-1, 1), (1, -1), (1.4, 1.4), (1.3, 0.8)):
    for how, let_go in LOST.items():
        fresh()
        group("Rig")
        bone("Skull", (0, 0), (0.2, 1))
        layers["Rig"].bone_set("Skull", scale=scale)
        group("Mouth", inside="Rig")
        bone("Jaw", (0.2, 1), (0.8, 1.3))
        bone("Tooth", (0.8, 1.3), (1, 1), "Jaw")
        bone("Tip", (1, 1), (1.3, 0.9), "Tooth")
        assert ops.armature.bone_parent_set(bone="Jaw", parent="Skull", parent_layer=str(layers["Rig"].id)) == FIN
        group("Lip", inside="Mouth")
        assert ops.layer.move_to_group(group=str(layers["Mouth"].id)) in (FIN, NO)
        bone("Edge", (1.1, 1.1), (1.4, 1.3))
        bone("Corner", (1.4, 1.3), (1.5, 1.7), "Edge")
        assert ops.armature.bone_parent_set(bone="Edge", parent="Tooth", parent_layer=str(layers["Mouth"].id)) == FIN
        go(10)
        at = get("Mouth", "Tooth")["position"]
        layers["Mouth"].bone_set("Tooth", position=(at[0] + 0.1, at[1]))
        settle()
        go(0)
        was = {}
        for frame in (0, 10):
            go(frame)
            was[frame] = {n: ends(g, n) for n, g in HUNG.items()}
        go(0)
        layers.active = layers["Rig" if how in ("delete the bone", "a plain group") else "Mouth"]
        assert let_go() == FIN, how
        assert get("Mouth", "Jaw")["outer_parent"] is None, how
        shown_there = {n: ends(g, n) for n, g in HUNG.items()} if doc.frame_current == 10 else None
        # A slide keyed under a frame stretched one way or flipped goes another way without it: the rest is what stays.
        for frame in (0, 10) if scale[0] == scale[1] else (0,):
            go(frame)
            for n, at in was[frame].items():
                assert off(ends(HUNG[n], n), at) < 1e-3, (scale, how, frame, n, at, ends(HUNG[n], n))
        if shown_there:
            go(10)
            for n, at in shown_there.items():
                assert off(ends(HUNG[n], n), at) < 1e-3, ("the frame it was done on", scale, n, at, ends(HUNG[n], n))

# --- Delete Bones: the child of a bone with an action of its own stays at rest ---------------------------------------------
fresh()
group("Rig")
bone("Hip", (0, 0), (0, 0.6))
bone("Arm", (0.2, 0.5), (0.8, 0.6), "Hip")
bone("Fore", (0.8, 0.6), (1.4, 0.6), "Arm")
layers["Rig"].select_bone("Arm")
assert ops.armature.bone_turn_action_new(direction="CCW") == FIN
assert ops.anim.action_set(name="") == FIN
go(12)
layers["Rig"].bone_set("Fore", angle=get("Rig", "Fore")["angle"] + 0.4)
go(0)
reopen()
layers.active = layers["Rig"]
was = ends("Rig", "Fore")
layers["Rig"].select_bone("Arm")
assert ops.armature.bone_delete() == FIN
assert off(ends("Rig", "Fore"), was) < 1e-3, (was, ends("Rig", "Fore"))
go(12)
go(0)
assert off(ends("Rig", "Fore"), was) < 1e-3

# --- Subdivide: a bone keyed longer, bigger or flipped carries on what hangs from it as before ------------------------------
for scale in ((1, 1.6), (1.5, 1.5), (1, -1)):
    fresh()
    group("Rig")
    bone("Arm", (0, 0), (1, 0))
    bone("Hand", (1, 0), (1.4, 0.1), "Arm")
    drawing("Cuff", 0.95, -0.05, "Arm", attached_to="TAIL")
    layers.active = layers["Rig"]
    go(10)
    layers["Rig"].bone_set("Arm", scale=scale)
    go(0)
    reopen()
    go(10)
    was = ends("Rig", "Hand"), shown("Cuff")
    go(0)
    layers.active = layers["Rig"]
    layers["Rig"].select_bone("Arm")
    assert ops.armature.subdivide(number_cuts="1") == FIN
    go(10)
    assert off(ends("Rig", "Hand"), was[0]) < 1e-3, (scale, was[0], ends("Rig", "Hand"))
    assert off(shown("Cuff"), was[1]) < 1e-3, scale

# --- Apply Pose as Rest: a bone that keeps its own angle whatever its parent does points as it did --------------------------
for kind in ("inherit off", "independent"):
    for op in (ops.armature.apply_pose_as_rest, ops.armature.apply_selected_as_rest):
        for own in (0, 0.4):
            fresh()
            group("Rig")
            bone("Body", (0, 0), (0, 1))
            bone("Arm", (0, 1), (1, 1), "Body")
            layers.active = layers["Rig"]
            if kind == "independent":
                assert ops.armature.constraint_add(type="INDEPENDENT_ANGLE", bone="Arm") == FIN
            else:
                assert ops.armature.bone_relations_set(bone="Arm", inherit_rotation="0") == FIN
            for frame, by in ((10, 0.6), (20, -0.3)):
                go(frame)
                layers["Rig"].bone_set("Body", angle=math.pi / 2 + by)
                layers["Rig"].bone_set("Arm", angle=get("Rig", "Arm")["angle"] + own * (frame == 10))
                keyed_whole()
            go(0)
            reopen()
            layers.active = layers["Rig"]
            was = {}
            for frame in (20, 10):
                go(frame)
                was[frame] = ends("Rig", "Arm")
            layers["Rig"].select_bone("Body")
            assert op() == FIN
            for frame in (10, 20, 10):
                assert off(ends("Rig", "Arm"), was[doc.frame_current]) < 1e-3, (kind, own, doc.frame_current)
                go(frame)

# --- Keep Animation: the pose on frame 0 is kept with the other frames' ----------------------------------------------------
for kw in ({"inherit_rotation": "0"}, {"inherit_scale": "NONE"}):
    fresh()
    group("Rig")
    bone("Root", (0, 0), (0, 1))
    bone("Arm", (0, 1), (1, 1), "Root")
    for frame, by in ((POSE, 0.6), (10, -0.5)):
        go(frame)
        layers["Rig"].bone_set("Root", angle=math.pi / 2 + by, scale=(1.4, 1.4))
        settle()
    go(0)
    reopen()
    layers.active = layers["Rig"]
    was = {}
    for frame in (POSE, 10, 0):
        go(frame)
        was[frame] = ends("Rig", "Arm")
    assert ops.armature.bone_relations_set(bone="Arm", keep_animation="1", **kw) == FIN
    for frame in (POSE, 10, 0):
        go(frame)
        assert off(ends("Rig", "Arm"), was[frame]) < 1e-3, (kw, frame)

# --- Keep Animation for a drawing: given another bone, let go of one, weighted anew ----------------------------------------
for how in ("other bone", "let go", "points", "weights"):
    fresh()
    group("Rig")
    bone("Arm", (0, 0), (1, 0))
    bone("Leg", (0, -1), (1, -1))
    drawing("Art", 0.3, 0.2, "Arm", deform="LAYER" if how != "weights" else "POINTS")
    for frame, by in ((POSE, 0.6), (10, -0.5)):
        go(frame)
        layers["Rig"].bone_set("Arm", angle=by)
        layers["Rig"].bone_set("Leg", angle=-by / 2)
        settle()
    go(0)
    reopen()
    layers.active = layers["Art"]
    was = {}
    for frame in (POSE, 10, 0):
        go(frame)
        was[frame] = shown("Art")
    if how == "weights":
        ops.mesh.select_all()
        assert ops.weight.automatic(keep_animation="1") == FIN
    else:
        kw = {"other bone": {"bone": "Leg"}, "let go": {"bone": ""}, "points": {"bone": "Leg", "deform": "POINTS"}}[how]
        assert ops.layer.parent_bone_set(keep_animation="1", **kw) == FIN
    for frame in (POSE, 10, 0):
        go(frame)
        assert off(shown("Art"), was[frame]) < 3e-3, (how, frame, off(shown("Art"), was[frame]))

# --- Bake Dynamics: with an action bone turning the bone too, and on one flipped along its length --------------------------
for scale, action in (((1, 1), True), ((1, -1), False), ((-1, -1), False)):
    fresh()
    group("Rig")
    bone("Body", (0, 0), (0, 1))
    bone("Tail", (0, 1), (1, 1), "Body")
    bone("Dial", (3, 0), (3.5, 0))
    layers.active = layers["Rig"]
    layers["Rig"].bone_set("Tail", scale=scale)
    if action:
        layers["Rig"].select_bone("Dial")
        assert ops.armature.bone_turn_action_new(direction="CCW") == FIN
        go(10)
        layers["Rig"].bone_set("Tail", angle=get("Rig", "Tail")["angle"] + 0.8)
        settle()
        assert ops.anim.action_set(name="") == FIN
    for frame, by in ((6, -0.4), (12, 0.5)):
        go(frame)
        layers["Rig"].bone_set("Body", angle=math.pi / 2 + by)
        if action and frame == 12:
            layers["Rig"].bone_set("Dial", angle=0.6)
        settle()
    go(0)
    layers.active = layers["Rig"]
    assert ops.armature.constraint_add(type="DYNAMICS", bone="Tail") == FIN
    doc.frame_end = 24
    reopen()
    frames = (1, 5, 8, 12, 16, 23)
    was = {}
    for frame in frames:
        go(frame)
        was[frame] = ends("Rig", "Tail")
    go(0)
    layers.active = layers["Rig"]
    layers["Rig"].select_bone("Tail")
    assert ops.armature.dynamics_bake() == FIN
    for frame in frames:
        go(frame)
        assert off(ends("Rig", "Tail"), was[frame]) < 5e-3, (scale, action, frame, was[frame], ends("Rig", "Tail"))

print("bones rehung ok")
