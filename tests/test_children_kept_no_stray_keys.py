"""A bone posed without its children keys on them only what had to change to keep them where they are: a child's angle
or size that came back the same but for rounding gets no key, which would hold the child still where it only passes.

Run with:  OpenAnimate --background --python tests/test_children_kept_no_stray_keys.py
"""

import math
import random

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}


def named(name):
    return next(l for l in layers.all() if l.name == name)


def bone(name):
    return next(b for b in named("Rig").bones if b["name"] == name)


def add(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]),
                                 tail_y=repr(tail[1]), parent=parent) == FIN
    ops.armature.select_none()


def rig(rnd):
    """A trunk, a branch on it and a twig on that, turned on frames 6 and 12; frame 15 shown, the branch picked."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.auto_freeze_keys = False
    ops.layer.new_bone()
    layers.active.name = "Rig"
    add("Trunk", (0, -1), (0.05, -0.52))
    add("Branch", (0, -0.5), (0.1, 0), "Trunk")
    add("Twig", (0.3, 0.4), (0.4, 0.8), "Branch")
    for frame in (6, 12):
        doc.frame_current = frame
        for name in ("Trunk", "Branch", "Twig"):
            named("Rig").bone_set(name, angle=round(rnd.uniform(-1.5, 1.5), 3))
    doc.frame_current = 15
    ops.armature.select_none()
    named("Rig").select_bone("Branch")


def keyed(name, channel, frame):
    return frame in [k["frame"] for k in named("Rig").keyframes('bones["%s"].%s' % (name, channel))]


def way(name, frames):
    out = []
    for frame in frames:
        doc.frame_current = frame
        out.append(bone(name)["angle"])
    return out


EDITS = {
    "sized": (lambda: ops.armature.resize(scale="0.9", without_children="1"), ("angle",)),
    "sized along": (lambda: ops.armature.resize(scale="0.9", axis="2", without_children="1"), ("angle", "scale")),
    "moved": (lambda: ops.armature.translate(move_x="0.1", move_y="0.05", without_children="1"), ("angle", "scale")),
    "turned": (lambda: ops.armature.rotate(angle="20", without_children="1"), ("scale",)),
}
for name, (edit, same) in EDITS.items():
    for seed in range(12):
        rig(random.Random(seed))
        before = way("Twig", range(6, 13))
        doc.frame_current = 15
        at = bone("Twig")
        assert edit() == FIN
        now = bone("Twig")
        assert math.dist(at["head"], now["head"]) < 1e-4 and math.dist(at["tail"], now["tail"]) < 1e-4, (name, seed)
        for channel in same:
            assert not keyed("Twig", channel, 15), "%s, rig %d: a stray key of its %s" % (name, seed, channel)
        if "angle" in same:
            after = way("Twig", range(6, 13))
            assert max(abs(a - b) for a, b in zip(before, after)) < 1e-6, (name, seed)
        # What did change is keyed.
        assert keyed("Twig", "position", 15), (name, seed)
        assert name != "turned" or keyed("Twig", "angle", 15), seed
print("test_children_kept_no_stray_keys: OK")
