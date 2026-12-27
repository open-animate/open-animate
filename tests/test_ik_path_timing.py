"""A pinned IK End's hand moves in the timing its chain's keys are given: Step holds it on each key, Linear takes it
evenly, a hold and an interval hold it, wherever the timeline changes them, and copies of the keys move as the ones
copied. The hand of a chain that isn't pinned goes on where its bones' keys take it, Custom timing too. The rig: an arm
of two bones with an IK End, its hand keyed in three places.

Run with:  OpenAnimate --background --python tests/test_ik_path_timing.py
"""

import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
KEYS = (4, 10, 16)


def made(pinned):
    assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
    doc.auto_key = True
    doc.frame_current = 0
    assert ops.layer.new_bone() == {'FINISHED'}
    rig = layers.active
    rig.name = "Arm"
    for name, head, tail, parent in (("Upper", (0, 0), (0.5, 0), ""), ("Fore", (0.5, 0), (1, 0.1), "Upper")):
        assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]),
                                     tail_y=str(tail[1]), parent=parent) == {'FINISHED'}
        ops.armature.select_none()
    assert ops.armature.ik_end_add(bone="Fore") == {'FINISHED'}
    if pinned:
        assert ops.armature.ik_pin_set(bone="Fore", type="IK_END", to="SCENE") == {'FINISHED'}
    for frame, x, y in zip(KEYS, (0.8, 0.5, 0.9), (0.4, 0.7, -0.2)):
        doc.frame_current = frame
        assert ops.armature.ik_drag(bone="Fore", type="IK_END", x=str(x), y=str(y)) == {'FINISHED'}
    doc.frame_current = 0


def pick_all():
    layers.active = layers["Arm"]
    layers["Arm"].selected = True
    ops.armature.select_none()
    doc.timeline_only_selected = False
    assert ops.anim.keys_select_all(action="SELECT") == {'FINISHED'}


def hand(frame):
    doc.frame_current = frame
    return tuple(next(b for b in layers["Arm"].bones if b["name"] == "Fore")["tail"])


def steps(first, last):
    at = [hand(f) for f in range(first, last + 1)]
    return [math.dist(a, b) for a, b in zip(at, at[1:])]


def apart(a, b):
    return max(math.dist(p, q) for p, q in zip(a, b))


# --- Pinned: the hand keeps the keys' timing -----------------------------------------------------------------------------
made(True)
way = [hand(f) for f in KEYS]
pick_all()
assert ops.anim.keys_interpolation_set(interp="STEP") == {'FINISHED'}
assert max(steps(4, 9)) < 1e-5 and max(steps(10, 15)) < 1e-5, ("held on each key", steps(4, 16))
assert ops.anim.keys_interpolation_set(interp="LINEAR") == {'FINISHED'}
for first, last in ((4, 10), (10, 16)):
    moved = steps(first, last)
    assert min(moved) > 0.01 and max(moved) - min(moved) < 1e-3, ("evenly from key to key", first, moved)
assert ops.anim.keys_interpolation_set(hold="3") == {'FINISHED'}
assert max(steps(4, 7)) < 1e-5 < min(steps(7, 10)), ("held three frames", steps(4, 10))
assert ops.anim.keys_interpolation_set(hold="0", interval="2") == {'FINISHED'}
assert [round(d, 5) == 0 for d in steps(4, 10)] == [True, False] * 3, ("on twos", steps(4, 10))
assert ops.anim.keys_interpolation_set(interval="1") == {'FINISHED'}
assert apart(way, [hand(f) for f in KEYS]) < 1e-4, "the keys' own poses stay"

# --- Only the keys picked change -------------------------------------------------------------------------------------------
doc.frame_current = 0
layers.active = layers["Arm"]
assert ops.anim.keys_select(frame_start="16") == {'FINISHED'}
assert ops.anim.keys_interpolation_set(interp="STEP") == {'FINISHED'}
assert min(steps(4, 10)) > 0.01 and max(steps(10, 15)) < 1e-5, steps(4, 16)

# --- Duplicated, the copies move as the keys copied ------------------------------------------------------------------------
for interp in ("LINEAR", "STEP"):
    doc.frame_current = 0
    pick_all()
    assert ops.anim.keys_interpolation_set(interp=interp) == {'FINISHED'}
    was = [hand(f) for f in range(0, 17)]
    assert ops.anim.keys_duplicate(frames="20") == {'FINISHED'}
    assert apart(was, [hand(f) for f in range(0, 17)]) < 2e-3, (interp, "the keys copied")
    assert apart(was, [hand(f) for f in range(20, 37)]) < 2e-3, (interp, "their copies")
    assert ops.ed.undo() == {'FINISHED'}

# --- Scaled to twice the time, it goes the same way at half the pace -------------------------------------------------------
doc.frame_current = 0
pick_all()
assert ops.anim.keys_interpolation_set(interp="LINEAR") == {'FINISHED'}
was = [hand(f) for f in range(4, 17)]
doc.frame_current = 0
assert ops.anim.keys_scale(factor="2") == {'FINISHED'}
assert apart(was, [hand(2 * f) for f in range(4, 17)]) < 2e-3, "scaled"

# --- Not pinned: the bones' keys take the hand, on the arc they turn it through -----------------------------------------------
made(False)
pick_all()
assert ops.anim.keys_interpolation_set(interp="LINEAR") == {'FINISHED'}
arc = [hand(f) for f in range(0, 17)]
assert ops.anim.keys_interpolation_set(interp="CUSTOM") == {'FINISHED'}
assert apart(arc, [hand(f) for f in range(0, 17)]) < 0.01, "still the arc, not the straight way of a path"

print("ik path timing ok")
