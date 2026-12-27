"""Keep Poses with a bone that shows its own angle whatever its parent's pose (Independent Angle, or Inherit Rotation
off): it points from its parent's rest, so a parent turned on frame 0 left it turned on every posed frame. One hung from
a bone in the bone layer around its own is kept too, as is what copies such a bone's angle.

Run with:  OpenAnimate --background --python tests/test_keep_poses_own_angle.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}
NAMES = ("Arm", "Fore", "Hand", "Copy")


def named(name):
    return next(l for l in layers.all() if l.name == name)


def bone(name, layer):
    return next(b for b in named(layer).bones if b["name"] == name)


def look(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def add(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]),
                                 tail_y=repr(tail[1]), parent=parent) == FIN
    ops.armature.select_none()


def new_rig(name):
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = name


def rig(kind, inside):
    """An arm, a forearm on its end and a hand with its own angle, in the arm's bone layer or in one inside it; posed on
    frame 16. A bone beside them copies the hand's angle."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    new_rig("Rig")
    add("Arm", (0, 0), (0.6, 0.1))
    add("Fore", (0.6, 0.1), (1.1, 0), "Arm")
    assert ops.armature.bone_relations_set(bone="Fore", connected="1") == FIN
    home = "Rig"
    if inside:
        home = "Inner"
        new_rig("Inner")
        assert ops.layer.move_to_group(group=str(named("Rig").id)) == FIN
        layers.active = named("Inner")
    add("Hand", (1.1, 0), (1.5, 0.1), "" if inside else "Fore")
    add("Copy", (0, 1), (0.4, 1))
    if inside:
        named("Inner").select_bone("Hand")
        assert ops.armature.bone_parent_set(bone="Hand", parent="Fore", parent_layer=str(named("Rig").id)) == FIN
        ops.armature.select_none()
    if kind == "independent":
        assert ops.armature.constraint_add(bone="Hand", type="INDEPENDENT_ANGLE") == FIN
    else:
        assert ops.armature.bone_relations_set(bone="Hand", inherit_rotation="0") == FIN
    assert ops.armature.constraint_add(bone="Copy", type="COPY_ROTATION") == FIN
    named(home).bone_constraint_set("Copy", 0, target="Hand", target_space="LOCAL", owner_space="LOCAL", mix_mode="ADD")
    doc.frame_current = 16
    named("Rig").bone_set("Arm", angle=bone("Arm", "Rig")["angle"] + 0.3)
    named(home).bone_set("Hand", angle=bone("Hand", home)["angle"] + 0.2)
    named(home).bone_set("Copy", angle=bone("Copy", home)["angle"] + 0.1)
    for name in {"Rig", home}:
        layers.active = named(name)
        ops.armature.select_all()
        assert ops.anim.keyframe_insert() == FIN
        ops.armature.select_none()
    look(16)
    return {"Arm": "Rig", "Fore": "Rig", "Hand": home, "Copy": home}


def shown(homes):
    return {n: (bone(n, homes[n])["head"], bone(n, homes[n])["tail"]) for n in NAMES}


EDITS = (("Arm", lambda: ops.armature.translate(move_x="0.2", move_y="0.1", keep_poses="1")),
         ("Arm", lambda: ops.armature.rotate(angle="30", keep_poses="1")),
         ("Arm", lambda: ops.armature.resize(scale="1.3", keep_poses="1")),
         ("Fore", lambda: ops.armature.rotate(angle="30", keep_poses="1")))
for kind in ("independent", "inherit off"):
    for inside in (False, True):
        for i, (picked, edit) in enumerate(EDITS):
            homes = rig(kind, inside)
            was = shown(homes)
            head, tail = was["Copy"]
            assert abs(math.atan2(tail[1] - head[1], tail[0] - head[0]) - 0.3) < 1e-4, "the copy adds the hand's turn"
            doc.frame_current = 0
            layers.active = named("Rig")
            ops.armature.select_none()
            named("Rig").select_bone(picked)
            assert edit() == FIN
            look(16)
            now = shown(homes)
            for n in NAMES:
                off = max(math.dist(a, b) for a, b in zip(was[n], now[n]))
                assert off < 1e-4, "%s, inside %s, edit %d: %s is %.3f off on frame 16" % (kind, inside, i, n, off)

# A parent only moved leaves the keys alone; Apply Pose as Rest keeps the poses on the other frames.
for kind in ("independent", "inherit off"):
    homes = rig(kind, False)
    keys = [(k["frame"], k["value"]) for k in named("Rig").keyframes('bones["Hand"].angle')]
    doc.frame_current = 0
    layers.active = named("Rig")
    ops.armature.select_none()
    for n in ("Arm", "Fore", "Hand"):
        named("Rig").select_bone(n, extend=True)
    assert ops.armature.translate(move_x="0.2", keep_poses="1") == FIN
    assert [(k["frame"], k["value"]) for k in named("Rig").keyframes('bones["Hand"].angle')] == keys
    homes = rig(kind, False)
    doc.frame_current = 30
    named("Rig").bone_set("Arm", angle=-0.4)
    named("Rig").bone_set("Hand", angle=0.7)
    look(16)
    was = shown(homes)
    look(30)
    layers.active = named("Rig")
    assert ops.armature.apply_pose_as_rest() == FIN
    look(16)
    now = shown(homes)
    for n in NAMES:
        off = max(math.dist(a, b) for a, b in zip(was[n], now[n]))
        assert off < 1e-4, "%s: %s is %.3f off on frame 16 after Apply Pose as Rest" % (kind, n, off)

# Apply Pose as Rest on the arm's bone layer, the hand in the one inside it: keyed or not, it points as it did.
for keyed in (True, False):
    homes = rig("inherit off", True)
    if not keyed:
        assert ops.wm.read_homefile(confirmed="1") == FIN
        doc.auto_key = True
        new_rig("Rig")
        add("Arm", (0, 0), (0.6, 0.1))
        new_rig("Inner")
        assert ops.layer.move_to_group(group=str(named("Rig").id)) == FIN
        layers.active = named("Inner")
        add("Hand", (0.6, 0.1), (1, 0.2))
        named("Inner").select_bone("Hand")
        assert ops.armature.bone_parent_set(bone="Hand", parent="Arm", parent_layer=str(named("Rig").id)) == FIN
        ops.armature.select_none()
        assert ops.armature.bone_relations_set(bone="Hand", inherit_rotation="0") == FIN
        doc.frame_current = 16
        named("Rig").bone_set("Arm", angle=0.5)
    doc.frame_current = 30
    named("Rig").bone_set("Arm", angle=-0.4)
    was = {}
    for frame in (16, 30):
        look(frame)
        was[frame] = (bone("Hand", "Inner")["head"], bone("Hand", "Inner")["tail"])
    layers.active = named("Rig")
    assert ops.armature.apply_pose_as_rest() == FIN
    for frame in (16, 30):
        look(frame)
        now = (bone("Hand", "Inner")["head"], bone("Hand", "Inner")["tail"])
        off = max(math.dist(a, b) for a, b in zip(was[frame], now))
        assert off < 1e-4, "keyed %s: the hand inside is %.3f off on frame %d" % (keyed, off, frame)
print("test_keep_poses_own_angle: OK")
