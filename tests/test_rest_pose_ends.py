"""Apply Pose as Rest comes to an end, with every keyed pose where it was, on a drawing far from the middle that an action adds
to: a point that can't be put exactly where it showed (numbers so far out are coarser than what counts as there) was once put
back on the same frame again and again.

Run with:  OpenAnimate --background --python tests/test_rest_pose_ends.py
"""

import faulthandler
import math
import random

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
FIN = {'FINISHED'}


def scene(rnd):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.auto_freeze_keys = False
    doc.frame_end = 40
    far = rnd.choice([0, 10, 40, 100])
    assert ops.layer.new_bone() == FIN
    rig = layers.active
    for name, head, tail, parent in (("a", (far, far), (far + 1, far), ""), ("b", (far + 1, far), (far + 2, far), "a"),
                                     ("dial", (0, 2), (1, 2), "")):
        assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]),
                                     tail_y=str(tail[1]), parent=parent) == FIN
    ops.layer.new()
    layers.active.name = "Art"
    ops.layer.move_to_group(group=str(rig.id))
    art = layers["Art"]
    art.add_curve([(far + x, far + y) for x, y in ((.1, .1), (.9, -.1), (1.5, .1), (1.9, -.1), (1.2, .3), (.4, .4))],
                  closed=True, fill=True)
    layers.active = art
    ops.mesh.select_all()
    rig.select_bone("a")
    rig.select_bone("b", extend=True)
    assert ops.weight.automatic() == FIN
    layers.active = rig

    def pose(frame, most, share, **bones):
        doc.frame_current = frame
        moved = {i: (rnd.uniform(-most, most), rnd.uniform(-most, most)) for i in range(6) if rnd.random() < share}
        for name, angle in bones.items():
            rig.bone_set(name, angle=angle)
        for i, (x, y) in moved.items():
            at = art.points[i]
            art.set_point(i, (at[0] + x, at[1] + y))
        doc.frame_current = frame + 1
        doc.frame_current = frame

    # Turning the dial moves some points and bends b.
    rig.select_bone("dial")
    assert ops.anim.action_new(name="dial", action_bone="1") == FIN
    pose(10, .2, .7, dial=1.0, b=.4)
    doc.frame_current = 0
    assert ops.anim.action_set(name="") == FIN
    frames = list(range(4, 40, rnd.choice([1, 2, 4])))
    for frame in frames:
        pose(frame, .1, .15, a=rnd.uniform(-1, 1), b=rnd.uniform(-1, 1), dial=rnd.uniform(0, 1))
    return rig, art, frames


def shown(art, frame):
    doc.frame_current = frame
    return [tuple(art.to_document(p)) for p in art.shown()[0]]


for seed in range(80, 90):
    rig, art, frames = scene(random.Random(seed))
    was = {f: shown(art, f) for f in frames}
    doc.frame_current = frames[len(frames) // 2]
    layers.active = rig
    faulthandler.dump_traceback_later(20, exit=True)
    assert ops.armature.apply_pose_as_rest() == FIN
    faulthandler.cancel_dump_traceback_later()
    for f in frames:
        off = max(math.dist(p, q) for p, q in zip(was[f], shown(art, f)))
        assert off < 1e-4, (seed, f, off)

print("rest pose ends: ok")
