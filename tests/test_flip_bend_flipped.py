"""Flip Bend on an IK End bends the chain the other way with its end where it is, also under a bone flipped by a pose or
on frame 0, however far the chain is bent: each joint goes to its mirror image across the line from base to end.

Run with:  OpenAnimate --background --python tests/test_flip_bend_flipped.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}
FRAME = 12


def rig():
    return next(l for l in layers.all() if l.name == "Rig")


def bone(name):
    return next(b for b in rig().bones if b["name"] == name)


def look(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def chain(joints, flipped, which):
    """Hips and bones hung from them through `joints`, an IK End on the last, so all of them bend; bone `which` flipped
    on frame `flipped` (None: none)."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    names = ["Hips"] + ["L%d" % i for i in range(1, len(joints))]
    ends = [((0, 0.5), (0, 0))] + list(zip(joints, joints[1:]))
    for i, (name, (head, tail)) in enumerate(zip(names, ends)):
        assert ops.armature.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]),
                                     tail_y=repr(tail[1]), parent=names[i - 1] if i else "") == FIN
        if i:
            assert ops.armature.bone_relations_set(bone=name, connected="1") == FIN
        ops.armature.select_none()
    layers.active = rig()
    assert ops.armature.ik_end_add(bone=names[-1]) == FIN
    if flipped is not None:
        doc.frame_current = flipped
        rig().bone_set(which, scale=(-1, 1))
    doc.frame_current = FRAME
    return names


def joints_of(names):
    look(FRAME)
    return [bone(names[0])["head"]] + [bone(n)["tail"] for n in names]


def mirrored(p, a, b):
    dx, dy = b[0] - a[0], b[1] - a[1]
    t = ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / (dx * dx + dy * dy)
    foot = (a[0] + dx * t, a[1] + dy * t)
    return (2 * foot[0] - p[0], 2 * foot[1] - p[1])


TWO = ((0, 0), (0.1, -1), (0, -2))
THREE = ((0, 0), (0.1, -0.7), (0.05, -1.4), (0, -2))
for joints, bends in ((TWO, (0.8, 1.2, 1.6, 2.0, 2.4, 2.7)), (THREE, (0.4, 0.8, 1.1, 1.4))):
    for flipped, which in ((None, ""), (FRAME, "Hips"), (0, "Hips"), (FRAME, "L1")):
        for bend in bends:
            names = chain(joints, flipped, which)
            rig().bone_set("L1", angle=bone("L1")["angle"] + 0.3)
            for name in names[2:]:
                rig().bone_set(name, angle=bone(name)["angle"] - bend)
            was = joints_of(names)
            assert ops.armature.ik_flip(bone=names[-1], type="IK_END") == FIN
            now = joints_of(names)
            what = (len(names), "bones,", which, "flipped on", flipped, "bent", bend)
            assert math.dist(was[-1], now[-1]) < 2e-3, (what, "the end stays", was[-1], now[-1])
            for p, q in zip(was, now):
                want = mirrored(p, was[0], was[-1])
                assert math.dist(want, q) < 2e-3, (what, "each joint mirrored", want, q)

print("ok")
