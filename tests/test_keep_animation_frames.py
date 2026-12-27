"""Keep Animation puts a drawing back on every frame it or its bones are keyed on, wherever it is done from: from
another frame in Edit Frame 0 or in Pose, and whatever the auto-keying is set to. A frame right on its own is keyed too where
a key on another frame would draw it away.

Run with:  OpenAnimate --background --python tests/test_keep_animation_frames.py
"""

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

print("keep_animation_frames: ok")
