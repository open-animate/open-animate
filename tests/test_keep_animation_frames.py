"""Keep Animation puts a drawing back on every frame it or its bones are keyed on, wherever it is done from: from
another frame in Edit Frame 0 or in Pose, and whatever the auto-keying is set to. A frame right on its own is keyed too where
a key on another frame would draw it away.

Run with:  OpenAnimate --background --python tests/test_keep_animation_frames.py
"""

import json
import math

import oanim

layers = oanim.data.layers
doc = oanim.data.document
ops = oanim.ops
wm = oanim.wm
FIN = {'FINISHED'}
SLEEVE = [(-1.3, -0.15), (-0.6, -0.15), (0.1, -0.15), (0.7, -0.15), (1.4, -0.15),
          (1.4, 0.15), (0.7, 0.15), (0.1, 0.15), (-0.6, 0.15), (-1.3, 0.15)]


def named(name):
    return next(l for l in layers.all() if l.name == name)


def go(frame):
    doc.frame_current = frame


def pose(name, frame, **values):
    go(frame)
    if "angle" in values:
        # (So a pose at rest is keyed as well.)
        named("Rig").bone_set(name, angle=values["angle"] + 0.5)
        go(frame + 1)
        go(frame)
    named("Rig").bone_set(name, **values)
    go(frame + 1)
    go(frame)


def sleeve(poses, bone=None):
    """An arm of two bones with a drawing along it, weighted to both (or on `bone`), the bones posed by `poses`."""
    ops.wm.read_homefile(confirmed="1")
    go(0)
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    rig = named("Rig")
    for name, a, b, parent in (("Up", (-1.5, 0), (0, 0), ""), ("Lo", (0, 0), (1.5, 0), "Up"),
                               ("Still", (0, -2), (1, -2), "")):
        ops.armature.bone_add(name=name, head_x=str(a[0]), head_y=str(a[1]), tail_x=str(b[0]), tail_y=str(b[1]),
                              parent=parent)
    ops.layer.new()
    layers.active.name = "Art"
    named("Art").add_curve(SLEEVE, closed=True)
    assert ops.layer.move_to_group(group=str(rig.id)) == FIN
    layers.active = named("Art")
    if bone:
        assert ops.layer.parent_bone_set(bone=bone) == FIN
    else:
        ops.mesh.select_all()
        assert ops.weight.automatic() == FIN
    for frame, name, angle in poses:
        pose(name, frame, angle=angle)
    go(0)


def pick(bone):
    """The drawing's points, and the bone their weights are changed for."""
    layers.active = named("Art")
    named("Rig").select_bone(bone)
    layers.active = named("Art")
    ops.mesh.select_all()


def shown(frames):
    out = {}
    for frame in frames:
        go(frame)
        out[frame] = named("Art").shown()[0]
    return out


def off(a, b):
    return {f: round(max(math.dist(p[:2], q[:2]) for p, q in zip(a[f], b[f])), 4) for f in a}


def kept(what, was, frames=None):
    now = off(was, shown(was))
    assert max(now[f] for f in (frames or was)) < 2e-3, (what, now)


# --- Weights changed on a posed frame, in Edit Frame 0 and in Pose, with every auto-keying -------------------------------
BENT = ((10, "Lo", 0.7), (10, "Up", -0.35), (20, "Lo", -1.2), (20, "Up", 0.6))
CHANGES = {
    "assign": lambda: ops.weight.assign(weight="1", keep_animation="1"),
    "remove": lambda: ops.weight.remove(keep_animation="1"),
    "clear": lambda: ops.weight.clear(keep_animation="1"),
    "clean": lambda: ops.weight.clean(threshold="0.4", keep_animation="1"),
    "paint": lambda: FIN if named("Art").weight_paint((0.5, 0.1), 1.0, "Up", weight=1.0, keep_animation=True) else set(),
}
for mode in ("EDIT_FRAME_0", "POSE"):
    for auto_key, auto_key_mode in ((True, "ADD_REPLACE"), (False, "ADD_REPLACE"), (True, "REPLACE")):
        for name, change in CHANGES.items():
            sleeve(BENT)
            was = shown((0, 10, 20))
            go(10)
            pick("Up")
            wm.set_edit_mode(mode)
            doc.auto_key, doc.auto_key_mode = auto_key, auto_key_mode
            weights = named("Art").weights
            assert change() == FIN, name
            assert named("Art").weights != weights, name
            assert (doc.auto_key, doc.auto_key_mode) == (auto_key, auto_key_mode), "the settings are left alone"
            assert wm.edit_mode() == mode, wm.edit_mode()
            doc.auto_key, doc.auto_key_mode = True, "ADD_REPLACE"
            wm.set_edit_mode("POSE")
            kept((mode, auto_key, auto_key_mode, name), was)

# --- A frame the change leaves right on its own is still right once a key on another frame draws on it -----------------------
AT_REST_FIRST = ((10, "Up", 0.0), (20, "Up", 0.9))
AT_REST_LAST = ((10, "Up", 0.9), (20, "Up", 0.0))


for poses in (AT_REST_FIRST, AT_REST_LAST, AT_REST_FIRST + ((30, "Up", 0.0), (40, "Up", -0.4))):
    frames = (0,) + tuple(f for f, _bone, _angle in poses)
    for name in ("assign", "clear"):
        sleeve(poses)
        was = shown(frames)
        go(0)
        pick("Still")
        assert CHANGES[name]() == FIN, name
        kept(("weights", name, poses), was)
    for how in ({"inherit_rotation": "0"}, {"inherit_scale": "NONE"}):
        sleeve(poses, bone="Lo")
        for frame, _bone, angle in poses:
            pose("Up", frame, scale=(1.0 + abs(angle), 1.0 + abs(angle)))
        was = shown(frames)
        go(0)
        layers.active = named("Rig")
        assert ops.armature.bone_relations_set(bone="Lo", keep_animation="1", **how) == FIN
        kept(("relations", how, poses), was)

# Nothing is keyed where nothing needs it: a bone keyed at rest alone, and no key on any other frame.
sleeve(((10, "Up", 0.0),))
pick("Still")
assert ops.weight.assign(weight="1", keep_animation="1") == FIN
assert not [f for f in named("Art").key_frames if f != 0], named("Art").key_frames

# --- Apply Pose as Rest: the frame applied, whose pose is the rest now, shows as it did ----------------------------------------
for first, second in ((0.7, -1.2), (1.6, -1.6)):
    for op in (ops.armature.apply_pose_as_rest, ops.armature.apply_selected_as_rest):
        sleeve(((10, "Lo", first), (20, "Lo", second)))
        was = shown((10, 20))
        go(10)
        layers.active = named("Rig")
        named("Rig").select_bone("Lo")
        assert op() == FIN
        kept(("apply", first, second), was)

# --- A drawing whose weights all move alike (one bone's, or it and one still on it) given a Parent Bone -----------------------
for still in (False, True):
    for bone, deform in (("Still", "LAYER"), ("Still", "POINTS"), ("Up", "LAYER")):
        sleeve(((5, "Up", 0.5), (15, "Up", -0.7)))
        if not still:
            pick("Up")
            assert ops.weight.assign(weight="1") == FIN
        go(0)
        was = shown((5, 15))
        go(0)
        layers.active = named("Art")
        assert ops.layer.parent_bone_set(bone=bone, deform=deform, keep_animation="1") == FIN
        kept(("weights alike", still, bone, deform), was)


# --- A frame keyed only by what else poses the bones: a constraint's influence, a bone of the group around, a bend ------------
def other_pose(kind, bone=None):
    sleeve(((5, "Up", 0.5), (15, "Up", 0.0)), bone)
    rig = named("Rig")
    layers.active = rig
    if kind == "influence":
        assert ops.armature.bone_add(name="Aim", head_x="0", head_y="2", tail_x=".5", tail_y="2", parent="") == FIN
        rig = named("Rig")
        rig.select_bone("Up")
        assert ops.armature.constraint_add(type="COPY_ROTATION", bone="Up") == FIN
        rig.bone_constraint_set("Up", 0, target="Aim", influence=0.0)
        pose("Aim", 5, angle=1.2)
        for frame, value in ((5, 0.0), (10, 1.0), (15, 0.0)):
            go(frame)
            named("Rig").bone_constraint_set("Up", 0, influence=value)
            go(frame + 1)
    elif kind.startswith("around"):
        assert ops.layer.select_none() == FIN and ops.layer.new_bone() == FIN
        layers.active.name = "Body"
        assert ops.armature.bone_add(name="Chest", head_x="-1.5", head_y="-1", tail_x="-1.5", tail_y="-.4", parent="") == FIN
        layers.active = named("Rig")
        assert ops.layer.move_to_group(group=str(named("Body").id)) == FIN
        layers.active = named("Rig")
        assert ops.armature.bone_parent_set(bone="Up", parent="Chest", parent_layer=str(named("Body").id)) == FIN
        go(10)
        if kind == "around":
            named("Body").bone_set("Chest", angle=2.3)
        else:
            # Played by another bone there, which nothing here hangs from.
            go(0)
            layers.active = named("Body")
            assert ops.armature.bone_add(name="Dial", head_x="3", head_y="3", tail_x="3.5", tail_y="3", parent="") == FIN
            named("Body").select_bone("Dial")
            assert ops.armature.bone_turn_action_new(direction="CCW") == FIN
            go(20)
            named("Body").bone_set("Chest", angle=2.3)
            go(21)
            go(0)
            assert ops.anim.action_set(name="") == FIN
            for frame, angle in ((5, .001), (10, 1.4), (15, 0)):
                go(frame)
                named("Body").bone_set("Dial", angle=angle)
                go(frame + 1)
            go(10)
        go(11)
    else:
        assert ops.armature.bendy_set(bone="Up", bendy="1") == FIN
        go(10)
        assert ops.armature.curve_handle_set(bone="Up", end="HEAD", x="-1.2", y="1.1") == FIN
        go(11)
    was = shown((5, 10, 15))
    go(0)
    return was


for kind in ("influence", "around", "around, by a dial", "bend"):
    was = other_pose(kind)
    pick("Still")
    assert ops.weight.assign(weight="1" if kind == "bend" else "0.5", keep_animation="1") == FIN
    kept(("weights", kind), was)
    if kind != "bend":
        was = other_pose(kind, "Up")
        layers.active = named("Art")
        assert ops.layer.parent_bone_set(bone="Still", keep_animation="1") == FIN
        kept(("parent bone", kind), was)
        was = other_pose(kind, "Lo")
        layers.active = named("Rig")
        assert ops.armature.bone_relations_set(bone="Lo", inherit_rotation="0", keep_animation="1") == FIN
        kept(("relations", kind), was)

# --- A bone a driver turns, by a bone keyed on a frame of its own: Keep Animation keeps that frame too -----------------------------------------
for source in ("bone", "layer", "layer by a layer", "layer by a bone", "layer by an action"):
    for change in ({"inherit_rotation": "0"}, {"inherit_scale": "NONE"}):
        ops.wm.read_homefile(confirmed="1")
        go(0)
        doc.auto_key = True
        layers.active.name = "Other"
        ops.layer.select_none()
        assert ops.layer.new_bone() == FIN
        layers.active.name = "Rig"
        for name, a, b, parent in (("Up", (0, 0), (1, 0), ""), ("Lo", (1, 0), (2, .1), "Up"), ("Hand", (2, .1), (2.5, .1), "Lo"),
                                   ("Knob", (0, 2), (.5, 2), "")):
            assert ops.armature.bone_add(name=name, head_x=str(a[0]), head_y=str(a[1]), tail_x=str(b[0]), tail_y=str(b[1]), parent=parent) == FIN
        for frame, angle in ((5, .5), (15, .05)):
            go(frame)
            named("Rig").bone_set("Up", angle=angle)
        def driver(layer, path, expression, source_layer, source_path):
            reads = {"name": "k", "layer": named(source_layer).id, "path": source_path, "component": -1}
            assert ops.anim.driver_add(layer=str(named(layer).id), path=path, expression=expression, vars=json.dumps([reads])) == FIN

        # What it reads is itself driven, by a layer or a bone, or moved by an action as a bone turns.
        layers.active = named("Other")
        ops.layer.new()
        layers.active.name = "First"
        knob = "Rig"
        if source == "layer by an action":
            # (By a bone of a bone layer of its own.)
            knob = "Dial"
            go(0)
            ops.layer.select_none()
            assert ops.layer.new_bone() == FIN
            layers.active.name = knob
            assert ops.armature.bone_add(name="Knob", head_x="0", head_y="3", tail_x=".5", tail_y="3") == FIN
            for l in layers.all():
                l.selected = l.name == "Other"
            layers.active = named("Other")
            assert ops.layer.move_to_group(group=str(named(knob).id)) == FIN
            layers.active = named(knob)
            ops.armature.select_none()
            named(knob).select_bone("Knob")
            assert ops.armature.bone_turn_action_new(direction="CCW") == FIN
            go(20)
            named("Other").rotation = 60
            go(21)
            go(0)
            assert ops.anim.action_set(name="") == FIN
        keyed = {"layer": "Other", "layer by a layer": "First"}.get(source)
        for frame, angle in ((5, .01), (10, 1), (15, 0)):
            go(frame)
            if keyed:
                named(keyed).rotation = angle * 50
            else:
                named(knob).bone_set("Knob", angle=angle)
        go(0)
        if source == "layer by a layer":
            driver("Other", "rotation", "k", "First", "rotation")
        elif source == "layer by a bone":
            driver("Other", "rotation", "k * 50", "Rig", 'bones["Knob"].angle')
        if source == "bone":
            driver("Rig", 'bones["Lo"].angle', "k", "Rig", 'bones["Knob"].angle')
        else:
            driver("Rig", 'bones["Lo"].angle', "k / 50", "Other", "rotation")

        def hands():
            out = []
            for frame in (5, 10, 15):
                go(frame)
                hand = next(b for b in named("Rig").bones if b["name"] == "Hand")
                out += [hand["head"], hand["tail"]]
            go(0)
            return out

        before = hands()
        assert math.dist(before[2], before[4]) > .1, "frame 10 has a pose of its own"
        layers.active = named("Rig")
        assert ops.armature.bone_relations_set(bone="Hand", keep_animation="1", **change) == FIN
        far = max(math.dist(p, q) for p, q in zip(before, hands()))
        assert far < 2e-3, (source, change, far)

def bones_at(frames, only=("Up", "Lo", "Still")):
    """Where the bones are: a drawing that would have moved with them is put back by keys of its own."""
    out = []
    for frame in frames:
        go(frame)
        out += [p for b in named("Rig").bones if b["name"] in only for p in (b["head"], b["tail"])]
    go(0)
    return out


def bones_kept(what, before, *where):
    far = max(math.dist(p, q) for p, q in zip(before, bones_at(*where)))
    assert far < 2e-3, (what, far)


# --- An action played by keys on its own Frame: those frames are kept too ---------------------------------------------------
for change in ("drawing", "rest"):
    sleeve(((5, "Up", .5), (15, "Up", .05)), "Lo")
    layers.active = named("Rig")
    rig_id = str(named("Rig").id)
    assert ops.anim.action_new(name="Act", layer=rig_id) == FIN
    for frame, angle in ((5, .2), (10, 1.4), (20, -.6)):
        pose("Lo", frame, angle=angle)
    go(0)
    assert ops.anim.action_set(name="") == FIN
    for frame, at in ((5, 1), (10, 10), (15, 0)):
        go(frame)
        ops.anim.action_play_set(name="Act", layer=rig_id, frame=str(at))
    go(10)
    assert abs(named("Rig").actions[0]["frame"] - 10) < 1e-4
    was, bones = shown((5, 10, 15)), bones_at((5, 10, 15))
    if change == "drawing":
        go(0)
        layers.active = named("Art")
        assert ops.layer.parent_bone_set(bone="Still", keep_animation="1") == FIN
    else:
        go(5)
        layers.active = named("Rig")
        assert ops.armature.apply_pose_as_rest(keep_animation="1") == FIN
    bones_kept(("an action's Frame", change), bones, (5, 10, 15))
    kept(("an action's Frame", change), was)

# --- A bone posed on frame 0 alone, which it holds on every frame: Apply Pose as Rest leaves it there ----------------------
def pose_zero():
    go(0)
    wm.set_edit_mode("POSE")


for frame in (0, 5):
    sleeve(((5, "Up", .6), (11, "Up", -.6)), "Still")
    doc.auto_freeze_keys = False  # (On, it holds the bone where it was on the frames keyed: not frame 0's pose alone.)
    pose_zero()
    named("Rig").bone_set("Still", angle=.3, position=(.2, -1.9))
    go(1)
    was, bones = shown((1, 5, 8, 11)), bones_at((1, 5, 8, 11), ["Still"])
    layers.active = named("Rig")
    pose_zero() if frame == 0 else go(frame)
    assert ops.armature.apply_pose_as_rest(keep_animation="1") == FIN
    bones_kept(("posed on frame 0", frame), bones, (1, 5, 8, 11), ["Still"])
    kept(("posed on frame 0", frame), was)

# --- A bone with a spring, let off its parent's turn: it points as it did where that is keyed, before the spring swings it ----
for spring in (False, True):
    ops.wm.read_homefile(confirmed="1")
    go(0)
    doc.auto_key = True
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    for name, a, b, parent in (("Chest", (0, 0), (0, 1), ""), ("Up", (0, 1), (1, 1), "Chest"), ("Hand", (1, 1), (1.6, 1), "Up")):
        assert ops.armature.bone_add(name=name, head_x=str(a[0]), head_y=str(a[1]), tail_x=str(b[0]), tail_y=str(b[1]), parent=parent) == FIN
    if spring:
        assert ops.armature.constraint_add(type="DYNAMICS", bone="Hand") == FIN
    for f, a in ((5, .3), (10, -.3), (16, .2)):
        go(f)
        named("Rig").bone_set("Chest", angle=math.pi / 2 + a)
    go(0)

    def ways():
        out = {}
        for f in (0, 5, 10, 16):
            go(0)
            go(f)
            b = next(b for b in named("Rig").bones if b["name"] == "Hand")
            out[f] = math.degrees(math.atan2(b["tail"][1] - b["head"][1], b["tail"][0] - b["head"][0]))
        return out

    was = ways()
    go(0)
    layers.active = named("Rig")
    assert ops.armature.bone_relations_set(bone="Hand", inherit_rotation="0", keep_animation="1") == FIN
    now = ways()
    assert max(abs(math.remainder(now[f] - was[f], 360)) for f in was) < (15 if spring else .1), (spring, was, now)
    if spring:
        # Its keys have none of the swing: with the spring gone it is where one that never had it is.
        go(0)
        assert ops.armature.constraint_remove(bone="Hand", index="0") == FIN
        now = ways()
        assert max(abs(math.remainder(now[f] - keyed[f], 360)) for f in was) < .1, (keyed, now)
    else:
        keyed = now

# --- Apply Pose as Rest keeping the animation, a spring on a bone: the swing isn't put into keys, so what follows the bones and has
# no keys gets none
for spring in ("", "Up", "Hand", "Chest"):
    ops.wm.read_homefile(confirmed="1")
    go(0)
    doc.auto_key = True
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    for name, a, b, parent in (("Chest", (0, 0), (0, 1), ""), ("Up", (0, 1), (1, 1), "Chest"), ("Hand", (1, 1), (1.6, 1), "Up")):
        assert ops.armature.bone_add(name=name, head_x=str(a[0]), head_y=str(a[1]), tail_x=str(b[0]), tail_y=str(b[1]), parent=parent) == FIN
    if spring:
        assert ops.armature.constraint_add(type="DYNAMICS", bone=spring) == FIN
    assert ops.layer.new() == FIN
    layers.active.name = "Glove"
    layers.active.add_curve([(1.1, .9), (1.5, .9), (1.5, 1.1), (1.1, 1.1)], closed=True, fill=True)
    if layers.active.parent is None or layers.active.parent.name != "Rig":
        assert ops.layer.move_to_group(group=str(named("Rig").id)) == FIN
    layers.active = named("Glove")
    assert ops.layer.parent_bone_set(bone="Hand") == FIN
    for f, a in ((5, .3), (10, -.4), (16, .2)):
        go(f)
        named("Rig").bone_set("Chest", angle=math.pi / 2 + a)
        named("Rig").bone_set("Hand", angle=a)
    go(10)
    layers.active = named("Rig")
    assert ops.armature.apply_pose_as_rest(keep_animation="1") == FIN
    assert not [f for f in named("Glove").key_frames if f], (spring, named("Glove").key_frames)

print("keep_animation_frames: ok")
