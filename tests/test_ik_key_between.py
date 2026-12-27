"""A key put on a pinned IK chain between two of its keys, with nothing touched, leaves the pose as it shows, on that
frame and around it: I, a channel's key diamond, a timeline row and a path's Add Key. The chain is keyed as IK turns it
there; its other keys, and a chain with no pin, are as they were.
Run: OpenAnimate --background --python tests/test_ik_key_between.py"""
import math

import oanim

ops = oanim.ops
BONES = ("Hip", "Thigh", "Shin", "Foot", "Toe")


def rig():
    return oanim.data.layers.active


def angle_of(name):
    return next(b["angle"] for b in rig().bones if b["name"] == name)


def leg(pin="SCENE", turn=0.0, keep_angle=False):
    """A leg posed on 0, 6 and 12, its foot pinned."""
    ops.wm.read_homefile()
    doc = oanim.data.document
    doc.auto_key = True
    doc.auto_freeze_keys = False
    doc.frame_current = 0
    assert ops.layer.new_bone() == {'FINISHED'}
    for name, parent, a, b in (("Hip", "", (0, -1), (0, 0)), ("Thigh", "Hip", (0, 0), (0.6, 0.15)),
                               ("Shin", "Thigh", (0.6, 0.15), (1.2, 0)), ("Foot", "Shin", (1.2, 0), (1.6, 0.1)),
                               ("Toe", "Foot", (1.6, 0.1), (1.8, 0.1))):
        ops.armature.bone_add(name=name, head_x=str(a[0]), head_y=str(a[1]), tail_x=str(b[0]), tail_y=str(b[1]),
                              parent=parent)
        ops.armature.select_none()
        if name in ("Shin", "Foot", "Toe"):
            ops.armature.bone_relations_set(bone=name, connected="1")
    for frame, moves in ((6, {"Thigh": -0.5 - turn, "Shin": -0.4, "Foot": -0.5}), (12, {"Thigh": 0.7, "Shin": -0.3})):
        doc.frame_current = frame
        for name, by in moves.items():
            rig().bone_set(name, angle=angle_of(name) + by)
    doc.frame_current = 0
    assert ops.armature.ik_end_add(bone="Foot") == {'FINISHED'}
    if pin:
        assert ops.armature.ik_pin_set(bone="Foot", type="IK_END", to=pin) == {'FINISHED'}
    rig().bone_constraint_set("Foot", 0, keep_angle=keep_angle)
    return doc


def shows():
    return {b["name"]: (*b["head"], *b["tail"]) for b in rig().bones}


def poses(doc):
    out = {}
    for frame in range(15):
        doc.frame_current = frame
        out[frame] = shows()
    return out


def off(a, b):
    return max(math.dist(a[n], b[n]) for n in a)


def keyed(name):
    return [k["frame"] for k in rig().keyframes(f'bones["{name}"].angle')]


def diamond(path):
    return lambda: ops.anim.keyframe_toggle(paths=path, layer=str(rig().id))


def add_key(bone):
    def act():
        oanim.data.document.motion_paths = True
        ops.wm.tool_motion_path()
        return ops.anim.motion_path_key_add(frame="3", type="KEYFRAME", layer=str(rig().id), bone=bone)
    return act


def insert():
    return ops.anim.keyframe_insert()


def row():
    return ops.anim.keys_insert(frame="3", layers=str(rig().id))


CASES = [("I", {}, insert), ("row", {}, row), ("add key", {}, add_key("Foot")), ("add key, shin", {}, add_key("Shin")),
         ("diamond", {}, diamond('bones["Thigh"].angle')), ("hip's diamond", {}, diamond('bones["Hip"].angle')),
         ("size's diamond", {}, diamond('bones["Shin"].scale')),
         ("turned round", {"turn": 2 * math.pi}, insert), ("turned round, diamond", {"turn": 2 * math.pi},
                                                           diamond('bones["Shin"].angle')),
         ("keep angle", {"keep_angle": True}, insert), ("keep angle, diamond", {"keep_angle": True},
                                                        diamond('bones["Thigh"].angle'))]
for label, how, act in CASES:
    doc = leg(**how)
    before = poses(doc)
    doc.frame_current = 3
    ops.armature.select_all()
    assert act() == {'FINISHED'}, label
    assert off(shows(), before[3]) < 1e-3, (label, "as keyed", off(shows(), before[3]))
    after = poses(doc)
    assert off(after[3], before[3]) < 1e-3, (label, "on its frame", off(after[3], before[3]))
    for frame in (0, 6, 12, 14):
        assert off(after[frame], before[frame]) < 1e-4, (label, "on another key", frame, off(after[frame], before[frame]))
    # Between, the foot goes on along its path; the leg bends within a little of how it did.
    if "turned" not in label:
        for frame in after:
            assert off(after[frame], before[frame]) < 0.02, (label, "around it", frame, off(after[frame], before[frame]))
    assert all(3 in keyed(name) for name in ("Hip", "Thigh", "Shin", "Foot")), label
    # Keep Angle turns the toe as the leg bends: keyed only then.
    if act is not insert and act is not row:
        assert keyed("Toe") == ([0, 3, 6] if how.get("keep_angle") else []), (label, keyed("Toe"))
    ops.ed.undo()
    undone = poses(doc)
    assert max(off(undone[f], before[f]) for f in undone) < 1e-5, (label, "undone")
    assert keyed("Hip") == [] and 3 not in keyed("Thigh"), (label, "undone")

# With no pin the bones' own keys are what shows: only what is asked for is keyed.
doc = leg(pin="")
before = poses(doc)
doc.frame_current = 3
assert diamond('bones["Thigh"].angle')() == {'FINISHED'}
assert off(shows(), before[3]) < 1e-5
assert 3 in keyed("Thigh") and 3 not in keyed("Shin") and keyed("Hip") == []

# A bone posed there and not keyed yet stands as put, and is keyed so.
doc = leg()
doc.auto_key = False
doc.frame_current = 3
rig().bone_set("Thigh", angle=angle_of("Thigh") + 0.3)
put = shows()
ops.armature.select_all()
assert ops.anim.keyframe_insert() == {'FINISHED'}
doc.frame_current = 4
doc.frame_current = 3
assert off(shows(), put) < 1e-4, off(shows(), put)

print("ik key between: ok")
