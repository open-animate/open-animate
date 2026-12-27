"""On Path, where what is keyed must stay where it shows: new keys as the app makes them (corners), a knob gone out and
back between two of the bone's own keys, keys added past the path's ends (Insert Keyframe, a row's, the path's, a pose
with Auto Keying while another bone is keyed later), a bone hanging from it on springs, and a knob posed on frame 0. And
a key added to a drawing keyed whole on 3s leaves its steps as they were.

Run with:  OpenAnimate --background --python tests/test_on_path_keys.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}


def rig():
    return layers["Rig"]


def build(turns_by=None):
    """A knob whose action carries the ear across, bending on the way with `turns_by`."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.path_show_all = True
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    for name, x, y, x2, y2, parent in (("Knob", 3, 3, 3.5, 3, ""), ("Ear", 0, 4, 1, 4, ""), ("Hair", 1, 4, 1, 3, "Ear"),
                                       ("Tail", 6, 0, 7, 0, "")):
        assert ops.armature.bone_add(name=name, head_x=str(x), head_y=str(y), tail_x=str(x2), tail_y=str(y2),
                                     parent=parent) == FIN
        ops.armature.select_none()
    assert ops.anim.action_new(name="Across") == FIN
    if turns_by:
        doc.frame_current = 12
        rig().bone_set("Ear", position=(-0.3, 3.9 + turns_by))
    doc.frame_current = 24
    rig().bone_set("Ear", position=(-0.6, 3.8))
    doc.frame_current = 25
    ops.anim.action_set(name="")
    doc.frame_current = 0
    rig().select_bone("Knob")
    assert ops.armature.bone_convert(type="CONTROLLER_2D") == FIN
    assert ops.armature.controller_side(side="RIGHT", action="Across") == FIN


def knob(*keys):
    for frame, x in keys:
        doc.frame_current = frame
        rig().bone_set("Knob", knob=(x, 0))
    doc.frame_current = 0


def shown(bone="Ear", frames=range(1, 49)):
    at = {}
    for f in frames:
        doc.frame_current = f
        at[f] = rig().bone_pose(bone)
    doc.frame_current = 0
    return at


def path():
    return dict(layer=str(rig().id), bone="Ear", head="1")


def on_path():
    assert ops.anim.motion_path_on_path(on="1", **path()) == FIN
    ops.armature.select_none()
    rig().select_bone("Ear")


def frames():
    return [k["frame"] for k in rig().keyframes('bones["Ear"].position')]


def off(a, b):
    return max((math.dist(a[f], b[f]), f) for f in a)


# --- New keys as the app makes them: the path the action bends stays bent.
build(0.3)
knob((6, 2.0), (30, 24.0))
was = shown()
on_path()
assert off(was, shown())[0] < 0.012, ("a bent path put On Path", off(was, shown()))

# --- A path that rounds as gently as one curve can: no control points, the handles at the keys carry it, corners or not.
oanim._oanim.new_keys_corners_set(False)
build(0.3)
oanim._oanim.new_keys_corners_set(True)
knob((6, 2.0), (30, 24.0))
was = shown()
on_path()
straight = max(abs((was[f][0] - was[6][0]) * (was[30][1] - was[6][1]) - (was[f][1] - was[6][1]) * (was[30][0] - was[6][0])) /
               math.dist(was[6], was[30]) for f in range(6, 31))
assert straight > 0.1, ("the action rounds the path", straight)
assert off(was, shown())[0] < 0.02, ("a rounded path put On Path", off(was, shown()))

# --- The knob out and back between two of the ear's own keys: one curve can't hold that.
build(0.3)
doc.frame_current = 30
rig().bone_set("Ear", position=(0.1, 4.2))
knob((15, 24.0), (30, 1.0))
was = shown()
on_path()
assert frames() == [0, 30], ("no keys added", frames())
assert off(was, shown())[0] < 0.02, ("out and back between two keys", off(was, shown()))

# --- Keys added past the path's last key, and between its keys: the ear stays, and goes on by the action.
for how in ("insert", "row", "path"):
    for at in (34, 20):
        build()
        knob((6, 2.0), (30, 24.0))
        on_path()
        knob((44, 8.0))
        was = shown()
        doc.frame_current = at
        if how == "insert":
            assert ops.anim.keyframe_insert() == FIN
        elif how == "row":
            assert ops.anim.keys_insert(frame=str(at), layers=str(rig().id), path='bones["Ear"].position') == FIN
        else:
            # (The playhead elsewhere: what the action adds is the key's own frame's.)
            doc.frame_current = 3
            assert ops.anim.motion_path_key_add(frame=str(at), type="KEYFRAME", **path()) == FIN
        assert at in frames(), (how, frames())
        now = shown()
        # (Between the old last key and the new one the ear goes from one to the other.)
        compared = {f: was[f] for f in was if not 30 < f < at}
        # (Insert Keyframe keys the knob too, which bends its own way on a little.)
        assert off(compared, now)[0] < (0.03 if how == "insert" else 0.01), (how, at, off(compared, now))

# --- Posed past the last key while another bone is keyed later: it lands where it is put, and the later pose stays.
build()
knob((6, 2.0), (30, 24.0))
doc.frame_current = 44
rig().bone_set("Tail", position=(6.5, 0.0))
on_path()
knob((44, 8.0))
was = shown()
doc.frame_current = 34
put = was[34][0] + 0.2, was[34][1]
rig().bone_set("Ear", position=put)
now = shown()
assert math.dist(now[34][:2], put) < 1e-3, ("it lands where it is put", now[34], put)
assert math.dist(now[44], was[44]) < 1e-3, ("the later pose stays", now[44], was[44])
assert off({f: was[f] for f in range(1, 31)}, now)[0] < 1e-3, "the path before it stays"

# --- A bone on springs hanging from the ear swings as it did.
build()
knob((6, 2.0), (12, 24.0), (30, 24.0))
rig().select_bone("Hair")
assert ops.armature.constraint_add(type="DYNAMICS", bone="Hair") == FIN
was = shown("Hair")
on_path()
assert off(was, shown("Hair"))[0] < 0.01, ("the hair swings otherwise", off(was, shown("Hair")))


# --- The knob posed on frame 0: the ear's setup stays, and frame 0's pose too.
def on_zero():
    rest = rig().bone_pose("Ear")
    ops.wm.edit_pose_toggle()
    pose = rig().bone_pose("Ear")
    ops.wm.edit_pose_toggle()
    return {"rest": rest, "pose": pose}


build()
rig().select_bone("Knob")
ops.wm.edit_pose_toggle()
rig().bone_set("Knob", knob=(12.0, 0))
ops.wm.edit_pose_toggle()
knob((20, 24.0))
was, zero = shown(), on_zero()
assert math.dist(zero["rest"], zero["pose"]) > 0.2, zero
on_path()
assert off(zero, on_zero())[0] < 1e-4, ("frame 0", zero, on_zero())
assert off(was, shown())[0] < 0.01, off(was, shown())

# --- A key added to a drawing keyed whole, on 3s: its steps play as they did.
assert ops.wm.read_homefile(confirmed="1") == FIN
doc.auto_key = True
ops.layer.select_none()
assert ops.anim.keys_interpolation_set(interp="SMOOTH", hold="0", interval="3") == FIN
assert ops.layer.new() == FIN
drawn = layers.active
drawn.add_curve([(0, 0), (1, 0), (1, 1), (0, 1)], closed=True, fill=True)
doc.frame_current = 12
drawn.set_point(0, (0.5, 0))


def steps():
    at = []
    for f in range(14):
        doc.frame_current = f
        at.append(round(drawn.points[0][0], 4))
    return at


was = steps()
assert len(set(was)) == 5, was
assert ops.anim.motion_path_key_add(frame="5", type="KEYFRAME", layer=str(drawn.id), drawing="1") == FIN
assert steps() == was, (was, steps())
ops.anim.keys_interpolation_set(interp="SMOOTH", hold="0", interval="1")

print("On Path keys tests passed")
