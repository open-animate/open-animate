"""Insert Keyframe on a pinned leg whose keys end in a Cycle changes what shows no more than on one with no Cycle: a key before the
Cycle key leaves the frames as they were, that time round and the ones after. A key past it ends the loop there, as it does for bones
with no pin: what comes before it stays. A key added on a looping position's motion path moves no dot either.

Run with:  OpenAnimate --background --python tests/test_insert_key_looping_chain.py
"""
import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}
END = 45


def rig(cycle, back, pinned=True):
    """Hip, thigh and shin keyed on 5, 10 and 15. `cycle`: the last keys play again, from `back` frames before (0: the first key)."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.frame_current, doc.frame_end = True, 0, END
    assert ops.layer.new_bone() == DONE
    leg = layers.active
    for name, head, tail, parent in (("hip", (0, 1), (0, .7), ""), ("thigh", (0, .7), (.2, 0), "hip"), ("shin", (.2, 0), (0, -.7), "thigh")):
        assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                     parent=parent) == DONE
    rest = {b["name"]: b["setup_angle"] for b in leg.bones}
    if pinned:
        assert ops.armature.ik_end_add(bone="shin") == DONE
        assert ops.armature.ik_pin_set(bone="shin", type="IK_END", to="SCENE") == DONE
    for frame, (turn, x) in {5: (.3, .1), 10: (-.3, -.15), 15: (.2, .05)}.items():
        doc.frame_current = frame
        leg.bone_set("hip", angle=rest["hip"] + turn, position=(x, 1.))
        leg.bone_set("thigh", angle=rest["thigh"] + turn)
        leg.bone_set("shin", angle=rest["shin"] - turn * 2)
    doc.frame_current = 0
    ops.anim.keys_deselect_all()
    if cycle:
        assert ops.anim.keys_select(layers=str(leg.id), frame_start="15", frame_end="15") == DONE
        assert ops.anim.keys_interpolation_set(interp="CYCLE", cycle_back=str(back)) == DONE
        ops.anim.keys_deselect_all()
    return leg


def shown(leg):
    out = {}
    for f in range(1, END + 1):
        doc.frame_current = f
        out[f] = [b[e] for b in leg.bones for e in ("head", "tail")]
    return out


def moved(leg, frame):
    """How far each frame moves as every bone is keyed on `frame`."""
    before = shown(leg)
    doc.frame_current = frame
    layers.active = leg
    ops.armature.select_all()
    assert ops.anim.keyframe_insert() == DONE
    after = shown(leg)
    return {f: max(math.dist(p, q) for p, q in zip(before[f], after[f])) for f in before}


for back in (0, 5):
    for frame in (3, 7, 12):
        plain, looping = moved(rig(False, back), frame), moved(rig(True, back), frame)
        assert max(looping.values()) < max(max(plain[f] for f in range(1, 15)), .005) + .005, (back, frame, looping)
    # Past the Cycle key, inside a time round
    for frame in (18, 27):
        looping, bare = moved(rig(True, back), frame), moved(rig(True, back, pinned=False), frame)
        # (The stretch into the Cycle key is Smooth, and leans on the new key: a later time round shows there what the first does.)
        start = 15 - back if back else 0
        first = {f: start + (f - 15) % (15 - start) for f in range(15, frame)}
        for far in (looping, bare):
            assert max([far[f] for f, of in first.items() if of <= 10] + [far[frame]]) < 1e-3, (back, frame, far)
            assert all(abs(far[f] - far[of]) < 1e-3 for f, of in first.items() if of > 10), (back, frame, far)
        leg = rig(True, back)
        moved(leg, frame)
        for f in (frame + 3, END):
            doc.frame_current = f
            last = [b["tail"] for b in leg.bones]
            doc.frame_current = frame
            assert max(math.dist(p, b["tail"]) for p, b in zip(last, leg.bones)) < 1e-3, ("the loop ends there", back, frame, f)
# A key added on the motion path of the hip's looping position, in the stretch into the Cycle key
for back in (0, 5):
    leg = rig(True, back, pinned=False)
    before = shown(leg)
    layers.active = leg
    ops.armature.select_none()
    leg.select_bone("hip")
    assert ops.anim.motion_path_key_add(frame="12", type="KEYFRAME", layer=str(leg.id), bone="hip") == DONE
    after = shown(leg)
    far = {f: math.dist(before[f][0], after[f][0]) for f in before}
    assert max(far.values()) < .01, (back, far)

print("insert key, looping chain: ok")
