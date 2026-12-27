"""Paste Pose onto a leg a pinned IK End holds, between its keys: pasted where it was copied it leaves the pose as
it shows, on that frame and on the leg's other keys, one bone of it or all; onto another frame between keys the
other keyed poses stay too. A pose applied from the library goes on the same way.

Run with:  OpenAnimate --background --python tests/test_pose_paste_ik_chain.py
"""

import math

import _oanim

import oanim

ops = oanim.ops
FIN = {'FINISHED'}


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


def stays(after, before, frames, tol, what):
    for frame in frames:
        moved = off(after[frame], before[frame])
        assert moved < tol, (what, "on frame", frame, moved)


def pick(names):
    ops.armature.select_none()
    for name in names or [b["name"] for b in rig().bones]:
        rig().select_bone(name, extend=True)


CASES = [(names, pin, paste_as, keep_angle) for names in (("Thigh",), ("Shin", "Foot"), ("Toe",), ())
         for pin, paste_as, keep_angle in (("SCENE", "KEYS", False), ("SCENE", "LOOK", False), ("SCENE", "KEYS", True),
                                           ("", "KEYS", False))
         if not (keep_angle and names == ("Toe",))]
for names, pin, paste_as, keep_angle in CASES:
    what = (names or "all", "pinned" if pin else "not pinned", paste_as, "Keep Angle" if keep_angle else "")
    doc = leg(pin=pin, keep_angle=keep_angle)
    before = poses(doc)
    doc.frame_current = 3
    pick(names)
    assert ops.pose.copy() == FIN and ops.pose.paste(paste_as=paste_as) == FIN, what
    after = poses(doc)
    stays(after, before, (0, 3, 6, 12, 14), 1e-3, what)
    stays(after, before, after, 0.02 if pin else 0.05, (what, "around it"))

# A pose from the library, put back where it was saved.
for names in (("Thigh",), ()):
    doc = leg()
    before = poses(doc)
    doc.frame_current = 3
    pick(names)
    assert ops.poselib.pose_new(name="Step") == FIN
    assert ops.poselib.apply(pose=str(_oanim.poses()[-1]["id"])) == FIN
    after = poses(doc)
    stays(after, before, after, 0.02, ("applied", names or "all"))

# Onto another frame between keys: the other keyed poses stay.
doc = leg()
before = poses(doc)
doc.frame_current = 3
pick(())
assert ops.pose.copy() == FIN
doc.frame_current = 9
assert ops.pose.paste(paste_as="KEYS") == FIN
after = poses(doc)
stays(after, before, (0, 6, 12), 1e-3, "pasted on 9")

print("OK: Paste Pose on a pinned leg between its keys")
