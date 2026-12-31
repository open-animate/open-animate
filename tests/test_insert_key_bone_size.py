"""Insert Keyframe on a bone sized with Auto Keying off: its size at rest stays, as a turn or a move keyed so leaves the
bone's, and the bone shows the size it was given. On a frame, in Pose on frame 0, in an action, where an action sizes the
bone as well, by the size's own key button, and with Auto Keying turned on for the next change.

Run with:  OpenAnimate --background --python tests/test_insert_key_bone_size.py
"""

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
FIN = {'FINISHED'}
SIZE = 'bones["stalk"].scale'


def at(frame):
    """`frame`, -1 for Pose on frame 0."""
    doc.frame_current = max(frame, 0) + 1
    doc.frame_current = max(frame, 0)
    if frame == -1:
        oanim.wm.set_edit_mode("POSE")


def bone(name="stalk"):
    return next(b for b in layers.active.bones if b["name"] == name)


def size():
    return tuple(round(v, 3) for v in bone()["scale"])


def near(a, b):
    return all(abs(p - q) < 2e-3 for p, q in zip(a, b))


def pick(name):
    ops.armature.select_none()
    layers.active.select_bone(name)


def flower(sized_by_action):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    at(0)
    doc.auto_key = True
    assert ops.layer.new_bone() == FIN
    layer = layers.active
    for name, x in (("stalk", 0), ("sun", 2)):
        ops.armature.select_none()
        assert ops.armature.bone_add(name=name, head_x=str(x), head_y="0", tail_x=str(x), tail_y="0.5", parent="") == FIN
    if sized_by_action:
        pick("sun")
        assert ops.armature.bone_turn_action_new(direction="CCW") == FIN
        at(10)
        layer.bone_set("stalk", scale=(1.3, 1.6))
        at(30)
        layer.bone_set("stalk", scale=(1.6, 2.4))
        at(0)
        assert ops.anim.action_set(name="") == FIN
        at(8)
        layer.bone_set("sun", angle=bone("sun")["setup_angle"] + 0.5)
        at(0)
    pick("stalk")
    return layer


def keyed(how):
    if how == "insert":
        assert ops.anim.keyframe_insert() == FIN
    elif how == "button":
        assert ops.anim.keyframe_toggle(layer=str(layers.active.id), paths=SIZE) == FIN
    else:
        doc.auto_key = True
        assert ops.armature.resize(scale="1.1") == FIN


for sized_by_action in (False, True):
    for frame in (8, -1):
        for how in ("insert", "button", "auto keying"):
            for by in ("1.25", "0.7"):
                layer = flower(sized_by_action)
                at(0)
                rest = size()
                at(frame)
                was = size()
                assert near(was, rest) == (frame == -1 or not sized_by_action)
                doc.auto_key = False
                assert ops.armature.resize(scale=by) == FIN
                put = size()
                keyed(how)
                if how == "auto keying":
                    put = tuple(v * 1.1 for v in put)
                case = sized_by_action, frame, how, by, rest, put
                assert near(size(), put), (case, size())
                for again in range(2):
                    at(0)
                    assert near(size(), rest), (case, "at rest", size())
                    at(frame)
                    assert near(size(), put), (case, "back", size())
                assert {0, max(frame, 0)} <= {k["frame"] for k in layer.keyframes(SIZE)}, case

# In an action: the main timeline has nothing of it.
layer = flower(False)
assert ops.anim.action_new(name="Swell") == FIN
at(8)
doc.auto_key = False
assert ops.armature.resize(scale="1.25") == FIN
assert ops.anim.keyframe_insert() == FIN
at(3)
at(8)
assert near(size(), (1.25, 1.25)), size()
at(0)
assert near(size(), (1, 1)), size()
assert ops.anim.action_set(name="") == FIN
for frame in (0, -1, 8):
    at(frame)
    assert near(size(), (1, 1)), (frame, size())
print("test_insert_key_bone_size ok")
