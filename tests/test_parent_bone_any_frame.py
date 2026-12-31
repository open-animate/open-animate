"""What a layer follows, and how (the Armature modifier's settings), is changed on any frame, the same for every frame: the
frame shown stays, what is posed there stays though not keyed, it is one undo step, and what frame 0 rests as is left alone.
Keep Animation from another frame gives what it gives from frame 0.

Run with:  OpenAnimate --background --python tests/test_parent_bone_any_frame.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN, NO = {'FINISHED'}, {'CANCELLED'}
FRAMES = (0, 5, 10, 15)


def find(name):
    return next(l for l in layers.all() if l.name == name)


def scene():
    """Two bones, keyed on frame 10; Art follows Arm."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    ops.layer.new_bone()
    rig = layers.active
    rig.name = "Rig"
    for name, y in (("Arm", 0), ("Leg", -1)):
        assert ops.armature.bone_add(name=name, head_x="0", head_y=str(y), tail_x="1", tail_y=str(y), parent="") == FIN
    ops.layer.new()
    layers.active.name = "Art"
    layers.active.add_curve([(k / 10, 0.1) for k in range(11)])
    if layers.active.parent is None:
        ops.layer.move_to_group(group=str(rig.id))
    layers.active = find("Art")
    assert ops.layer.parent_bone_set(bone="Arm") == FIN
    doc.auto_key = True
    doc.frame_current = 10
    find("Rig").bone_set("Arm", angle=0.8, scale=(1, 1.5))
    find("Rig").bone_set("Leg", angle=-0.5)
    layers.active = find("Rig")
    ops.armature.select_all()
    ops.anim.keyframe_insert()
    layers.active = find("Art")


def shown():
    return [p[:2] for p in find("Art").shown()[0]]


def looks():
    now, out = doc.frame_current, {}
    for f in FRAMES:
        doc.frame_current = f
        out[f] = shown()
    doc.frame_current = now
    return out


def far(a, b):
    return max(math.dist(p, q) for p, q in zip(a, b))


def alike(a, b, what, tol=1e-4):
    for f in FRAMES:
        assert far(a[f], b[f]) < tol, (what, f, far(a[f], b[f]))


# --- Every setting: from frame 10 as from frame 0 ----------------------------------------------------------------------------
SETTINGS = ({"head": "0.4"}, {"tail": "0.4"}, {"deform": "LAYER"}, {"attached_to": "TAIL"}, {"bone": "Leg"}, {"bone": ""},
            {"follow": "WEIGHTS"}, {"bone": "Leg", "keep_animation": "1"}, {"bone": "", "keep_animation": "1"})
for args in SETTINGS:
    got = []
    for frame in (0, 10, 5):
        scene()
        rest = looks()[0]
        doc.frame_current = frame
        assert ops.layer.parent_bone_set(**args) == FIN, (args, frame)
        assert doc.frame_current == frame, "the frame shown stays"
        here = shown()
        got.append(looks())
        assert far(here, got[-1][frame]) < 1e-5, ("shown at once as it is on coming back", args, frame)
        assert far(rest, got[-1][0]) < 1e-5, ("at rest nothing moves", args, frame)
    alike(got[0], got[1], (args, "from frame 10"))
    alike(got[0], got[2], (args, "from between the keys"))

# --- One undo step; pressed twice changes nothing --------------------------------------------------------------------------
scene()
was = looks()
assert ops.layer.parent_bone_set(head="0.4") == FIN and ops.layer.parent_bone_set(head="0.4") == NO
assert far(looks()[10], was[10]) > 0.01
assert ops.ed.undo() == FIN
assert find("Art").parent_bone_head == 0
alike(looks(), was, "one undo step")

# --- A pose not keyed yet stays -------------------------------------------------------------------------------------------------
scene()
doc.auto_key = False
doc.frame_current = 15
find("Rig").bone_set("Arm", angle=1.4)
assert ops.layer.parent_bone_set(tail="0.3") == FIN
assert abs(next(b for b in find("Rig").bones if b["name"] == "Arm")["angle"] - 1.4) < 1e-5, "the bone as it was posed"
# Refused, that pose is there still, with Keep Animation too.
for args in ({"tail": "0.3"}, {"bone": "Arm", "keep_animation": "1"}, {"bone": "Nobody", "keep_animation": "1"}):
    assert ops.layer.parent_bone_set(**args) == NO, args
    assert doc.frame_current == 15
    assert abs(next(b for b in find("Rig").bones if b["name"] == "Arm")["angle"] - 1.4) < 1e-5, args

# With Keep Animation, which goes by way of frame 0, it stays too, and what is keyed is as it was.
for args in ({"bone": "Leg", "keep_animation": "1"}, {"bone": "", "keep_animation": "1"}):
    scene()
    doc.auto_key = False
    doc.frame_current = 15
    assert ops.layer.parent_bone_set(**args) == FIN
    without = looks()
    scene()
    doc.auto_key = False
    doc.frame_current = 15
    find("Rig").bone_set("Arm", angle=1.4)
    keys = find("Rig").keyframes('bones["Arm"].angle')
    assert ops.layer.parent_bone_set(**args) == FIN and doc.frame_current == 15
    arm = lambda: next(b for b in find("Rig").bones if b["name"] == "Arm")
    assert abs(arm()["angle"] - 1.4) < 1e-5, ("the pose not keyed", args, arm()["angle"])
    assert find("Rig").keyframes('bones["Arm"].angle') == keys, "and still not keyed"
    doc.frame_current = 10
    doc.frame_current = 15
    assert abs(arm()["angle"] - 0.8) < 1e-5, "gone on another frame, as any pose not keyed is"
    alike(looks(), without, ("the animation kept as with nothing posed", args))

print("parent bone on any frame: ok")
