"""A pose put on another character, or on a drawing that is locked: flipped, the points go onto that character's drawings as its bones'
turns go onto its bones, the first one's left as they were; the pose of a hand's bone layer doesn't land on the bone of the same
name of a character without one, where the body has its own pose for it; and a locked drawing's points stay.

Run with:  OpenAnimate --background --python tests/test_pose_other_character.py
"""
import _oanim
import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}


def named(name, inside=None):
    return next(l for l in layers.all() if l.name == name and (inside is None or (l.parent and l.parent.name == inside)))


def group(name, into=None):
    ops.layer.select_none()
    assert ops.layer.new_bone() == DONE
    layers.active.name = name
    if into and (layers.active.parent is None or layers.active.parent.name != into):
        assert ops.layer.move_to_group(group=str(named(into).id)) == DONE
    if not into and layers.active.parent is not None:
        assert ops.layer.move_to_group(group="0") == DONE
    layers.active = named(name)


def bone(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent=parent) == DONE
    ops.armature.select_none()


def drawing(name, points, rig, by):
    layers.active = named(rig)
    assert ops.layer.new() == DONE
    layers.active.name = name
    layers.active.add_curve(points, closed=True, fill=True)
    if layers.active.parent is None or layers.active.parent.name != rig:
        assert ops.layer.move_to_group(group=str(named(rig).id)) == DONE
    layers.active = named(name)
    assert ops.layer.parent_bone_set(bone=by) == DONE


def turn(rig, name):
    b = next(b for b in named(rig).bones if b["name"] == name)
    return round(b["angle"] - b["setup_angle"], 3)


def turned(rig, name, by):
    b = next(b for b in named(rig).bones if b["name"] == name)
    named(rig).bone_set(name, angle=b["setup_angle"] + by)


def fresh():
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current, doc.auto_key = 0, True


def with_bones(rig):
    layers.active = named(rig)
    ids = ",".join(str(l.id) for l in layers.all() if l.type == "VECTOR" and l.point_count)
    assert ops.layer.edit_with_bones_set(on="1", layers=ids) == DONE


def pick(rig, points):
    ops.layer.select_none()
    layers.active = named(rig)
    for l in layers.all():
        if l.type == "VECTOR":
            l.select_points(range(l.point_count) if points else [], False)
    layers.active = named(rig)
    ops.armature.select_all()


BOX = [(.6, -.3), (1, -.3), (1, .1), (.6, .1)]

# --- Flipped onto a copy of the character -------------------------------------------------------------------------------------
fresh()
group("Rig")
bone("Root", (0, -1), (0, 0))
bone("Arm_L", (.2, 0), (1, 0), "Root")
bone("Arm_R", (-.2, 0), (-1, 0), "Root")
drawing("Ear_L", BOX, "Rig", "Arm_L")
drawing("Ear_R", [(-x, y) for x, y in BOX], "Rig", "Arm_R")
with_bones("Rig")
ops.layer.select_none()
layers.active = named("Rig")
assert ops.layer.duplicate() == DONE
copy = layers.active.name
named(copy).location_x = 4
assert copy != "Rig" and named("Ear_R", copy).id != named("Ear_R", "Rig").id
doc.frame_current = 10
turned("Rig", "Arm_L", .5)
named("Ear_L", "Rig").set_point(1, (1.2, -.6))
pick("Rig", True)
assert ops.pose.copy() == DONE
doc.frame_current = 20
pick(copy, False)
places = lambda: {(rig, ear): tuple(round(v, 3) for v in named(ear, rig).points[1][:2])
                  for rig in ("Rig", copy) for ear in ("Ear_L", "Ear_R")}
was = places()
assert ops.pose.paste_flipped(paste_as="KEYS", selected_mask="0") == DONE
now = places()
assert turn(copy, "Arm_R") == -.5, turn(copy, "Arm_R")
assert all(now["Rig", ear] == was["Rig", ear] for ear in ("Ear_L", "Ear_R")), ("the first character's ears stay", was, now)
assert now[copy, "Ear_R"] == (-1.2, -.6), (was, now)
assert now[copy, "Ear_L"] == (1, -.3), (was, now)

# --- With a hand's bone layer, onto a character without one ----------------------------------------------------------------------
fresh()
group("Rig")
bone("Root", (0, -1), (0, 0))
bone("Arm", (0, 0), (1, 0), "Root")
group("Hand", "Rig")
bone("Root", (1, 0), (1.3, 0))
bone("Finger", (1.3, 0), (1.6, 0), "Root")
group("Robot")
bone("Root", (3, -1), (3, 0))
bone("Arm", (3, 0), (4, 0), "Root")
bone("Finger", (4, 0), (4.3, 0), "Arm")
doc.frame_current = 10
for rig, name, by in (("Rig", "Root", .3), ("Rig", "Arm", .5), ("Hand", "Root", -.9), ("Hand", "Finger", .6)):
    turned(rig, name, by)
pick("Rig", False)
assert ops.pose.copy() == DONE
pick("Robot", False)
assert ops.pose.paste(paste_as="KEYS", selected_mask="0") == DONE
got = {name: turn("Robot", name) for name in ("Root", "Arm", "Finger")}
assert got == {"Root": .3, "Arm": .5, "Finger": .6}, got

# --- From the library, a drawing locked since ---------------------------------------------------------------------------------------
fresh()
group("Rig")
bone("Arm", (0, 0), (1, 0))
drawing("Art", BOX, "Rig", "Arm")
with_bones("Rig")
doc.frame_current = 10
turned("Rig", "Arm", .5)
named("Art").set_point(1, (1.3, -.5))
pick("Rig", True)
assert ops.poselib.pose_new(name="Up") == DONE
doc.frame_current = 20
turned("Rig", "Arm", 0)
named("Art").set_point(1, (1, -.3))
pose = str(next(p["id"] for p in _oanim.poses() if p["name"] == "Up"))
for locked in (True, False):
    doc.frame_current = 20
    named("Art").locked = locked
    assert ops.poselib.apply(pose=pose) == DONE
    assert turn("Rig", "Arm") == .5
    at = tuple(round(v, 3) for v in named("Art").points[1][:2])
    assert at == ((1, -.3) if locked else (1.3, -.5)), (locked, at)

print("pose other character: ok")
