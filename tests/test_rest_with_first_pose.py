"""Apply Pose as Rest Pose with Keep Animation where only some bones have a pose on frame 0: frame 0 as it is posed shows as it did, each
bone given its place there, those with keys on later frames alone and those with none. Without a pose on frame 0 none is made.

Run with:  OpenAnimate --background --python tests/test_rest_with_first_pose.py
"""

import math

import oanim

ops, doc, layers, wm = oanim.ops, oanim.data.document, oanim.data.layers, oanim.wm
DONE = {"FINISHED"}
POSE = -1


def go(frame):
    doc.frame_current = max(frame, 0) + 1
    doc.frame_current = max(frame, 0)
    if frame <= 0:
        wm.set_edit_mode("POSE" if frame == POSE else "EDIT")


def info(name):
    return next(b for b in rig.bones if b["name"] == name)


def turn(name, frame, by, slide=0.):
    go(frame)
    values = {"angle": info(name)["setup_angle"] + by}
    if slide:
        x, y = info(name)["setup_position"][:2]
        values["position"] = (x + slide, y - slide)
    rig.bone_set(name, **values)


def action(name):
    if doc.action != name:
        assert ops.anim.action_set(name=name) == DONE


def shown():
    out = {}
    for name in ("", "wave"):
        action(name)
        for frame in (POSE, 1, 5, 10, 20, 30):
            go(frame)
            out[name, frame] = [p[:2] for b in rig.bones for p in (b["head"], b["tail"])]
    return out


for begins in (("", "wave"), ("",), ("wave",), ()):
    for applied in (("", 20), ("wave", 10)):
        assert ops.wm.read_homefile(confirmed="1") == DONE
        doc.auto_key, doc.auto_freeze_keys = True, False
        go(0)
        assert ops.layer.new_bone() == DONE
        rig = layers.active
        # Up is posed on frame 0, Fore on later frames alone, Hand in the action alone.
        for name, head, tail, parent in (("Up", (0, 0), (1, .2), ""), ("Fore", (1, .2), (2, 0), "Up"), ("Hand", (2, 0), (2.5, .3), "Fore")):
            ops.armature.select_none()
            assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                         parent=parent) == DONE
        turn("Up", 10, -.2)
        turn("Up", 20, .6)
        turn("Fore", 10, .5, .1)
        turn("Fore", 20, -.7)
        if "" in begins:
            turn("Up", POSE, .8)
        go(0)
        assert ops.anim.action_new(name="wave") == DONE
        turn("Up", 10, .3)
        turn("Hand", 10, -.9, .2)
        if "wave" in begins:
            turn("Up", POSE, -.6)
        go(0)
        action("")
        posed = rig.frame0_posed
        was = shown()
        action(applied[0])
        go(applied[1])
        layers.active = rig
        ops.armature.select_none()
        assert ops.armature.apply_pose_as_rest() == DONE
        now = shown()
        for (name, frame), places in was.items():
            off = max(math.dist(p, q) for p, q in zip(places, now[name, frame]))
            # (Where nothing is posed on frame 0 it goes with the new rest, and the way from there to the first keys with it.)
            assert off < 1e-3 or name not in begins and frame < 10, (begins, applied, name, frame, off)
        action("")
        go(0)
        assert rig.frame0_posed == posed

print("rest with a first pose: ok")
