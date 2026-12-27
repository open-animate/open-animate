"""Inside an action a pinned IK End's hand goes by the action's own keys: the bends and the timing given to its path on
the main timeline shape nothing there, whether the action is the arm's or a bone layer's around it, and nothing done in
the action changes them. The rig: an arm of two bones, its hand pinned to the scene.

Run with:  OpenAnimate --background --python tests/test_ik_path_in_action.py
"""

import math
import os
import tempfile

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
FRAMES = range(0, 20)


def rig(name, inside=None):
    if inside is None:
        ops.layer.select_none()
    else:
        layers.active = layers[inside]
    assert ops.layer.new_bone() == {'FINISHED'}
    made = layers.active
    made.name = name
    parent = made.parent.id if made.parent is not None else 0
    want = layers[inside].id if inside else 0
    if parent != want:
        assert ops.layer.move_to_group(group=str(want)) == {'FINISHED'}


def bone(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]),
                                 tail_y=str(tail[1]), parent=parent) == {'FINISHED'}
    ops.armature.select_none()


def drag(frame, x, y):
    doc.frame_current = frame
    layers.active = layers["Arm"]
    assert ops.armature.ik_drag(bone="Fore", type="IK_END", x=str(x), y=str(y)) == {'FINISHED'}


def hand(frame):
    doc.frame_current = frame
    return tuple(next(b for b in layers["Arm"].bones if b["name"] == "Fore")["tail"])


def apart(a, b):
    return max(math.dist(p, q) for p, q in zip(a, b))


def path_args():
    return dict(layer=str(layers["Arm"].id), bone="Fore", ik="1")


def run(owner, bent):
    """The hand on the main timeline (its path bent, or straight), then in an action of `owner` keyed on the same
    frames, then on the main timeline again."""
    assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
    doc.auto_key = True
    doc.frame_current = 0
    if owner == "Body":
        rig("Body")
        bone("Hip", (-1, -1), (-1, -0.5))
    rig("Arm", "Body" if owner == "Body" else None)
    bone("Upper", (0, 0), (0.5, 0))
    bone("Fore", (0.5, 0), (1, 0.1), "Upper")
    assert ops.armature.ik_end_add(bone="Fore") == {'FINISHED'}
    assert ops.armature.ik_pin_set(bone="Fore", type="IK_END", to="SCENE") == {'FINISHED'}
    drag(8, 0.8, 0.4)
    drag(16, 0.9, -0.2)
    if bent:
        doc.motion_paths = True
        layers["Arm"].select_bone("Fore")
        x, y = hand(12)
        assert ops.anim.motion_path_control_add(frame="12", **path_args()) == {'FINISHED'}
        assert ops.anim.motion_path_control_move(frame="16", index="0", x=str(x - 0.4), y=str(y),
                                                 **path_args()) == {'FINISHED'}
    main = [hand(f) for f in FRAMES]
    doc.frame_current = 0
    layers.active = layers[owner]
    assert ops.anim.action_new(name="Wave", layer=str(layers[owner].id)) == {'FINISHED'}
    drag(8, 0.7, 0.5)
    drag(16, 0.6, -0.5)
    action = [hand(f) for f in FRAMES]
    # Nothing in the action takes hold of the main timeline's path, which it doesn't follow.
    ops.anim.motion_path_control_move(frame="16", index="0", x="0.1", y="0.1", **path_args())
    layers["Arm"].selected = True
    doc.timeline_only_selected = False
    assert ops.anim.keys_select_all(action="SELECT") == {'FINISHED'}
    assert ops.anim.keys_interpolation_set(interp="STEP") == {'FINISHED'}
    assert math.dist(hand(8), hand(15)) < 1e-5, "Step holds the hand in the action too"
    doc.action = ""
    assert doc.action == ""
    return main, action, [hand(f) for f in FRAMES]


for owner in ("Arm", "Body"):
    straight, bent = run(owner, False), run(owner, True)
    assert apart(straight[0], bent[0]) > 0.1, "the main timeline's path is bent"
    assert apart(straight[1], bent[1]) < 1e-3, (owner, "the action's hand goes its own way", apart(straight[1], bent[1]))
    assert apart(bent[0], bent[2]) < 1e-4, (owner, "the main timeline's as it was", apart(bent[0], bent[2]))

# The main timeline cleared, all but the bend its path has on frame 0: the action goes as it did, reopened too.
assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
doc.auto_key = True
doc.frame_current = 0
rig("Arm")
bone("Upper", (0, 0), (0.5, 0))
bone("Fore", (0.5, 0), (1, 0.1), "Upper")
assert ops.armature.ik_end_add(bone="Fore") == {'FINISHED'}
assert ops.armature.ik_pin_set(bone="Fore", type="IK_END", to="SCENE") == {'FINISHED'}
drag(8, 0.8, 0.4)
drag(16, 0.9, -0.2)
doc.frame_current = 0
assert ops.anim.motion_path_handle(frame="0", side="1", x="1.0", y="0.6", **path_args()) == {'FINISHED'}
layers.active = layers["Arm"]
assert ops.anim.action_new(name="Wave", layer=str(layers["Arm"].id)) == {'FINISHED'}
drag(8, 0.7, 0.5)
drag(16, 0.6, -0.5)
doc.frame_current = 0
doc.action = ""


def waved():
    layers.active = layers["Arm"]
    assert ops.anim.action_set(name="Wave", layer=str(layers["Arm"].id)) == {'FINISHED'}
    out = [hand(f) for f in FRAMES]
    copy = os.path.join(tempfile.mkdtemp(prefix="oanim_ik_"), "open.oanim")
    assert ops.wm.save_copy(filepath=copy) == {'FINISHED'}
    doc.frame_current = 0
    doc.action = ""
    return out, copy


was, _ = waved()
layers.active = layers["Arm"]
layers["Arm"].selected = True
doc.frame_current = 0
assert ops.anim.timeline_clear() == {'FINISHED'}
now, copy = waved()
assert apart(was, now) < 1e-4, ("the main timeline cleared", apart(was, now))
assert ops.wm.open_mainfile(filepath=copy, confirmed="1") == {'FINISHED'}
assert doc.action == "Wave"
now = [hand(f) for f in FRAMES]
assert apart(was, now) < 1e-4, ("reopened inside the action", apart(was, now))

print("ik path in action ok")
