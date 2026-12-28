"""Apply Pose as Rest Pose with Keep Animation carries the poses saved in the Asset Shelf along: each shows what it showed, its bones
and its points, though the rest its numbers are changes from is another. With Keep Animation off they stay as they are saved.

Run with:  OpenAnimate --background --python tests/test_poses_new_rest.py
"""

import math

import _oanim
import oanim

ops, doc, layers, wm = oanim.ops, oanim.data.document, oanim.data.layers, oanim.wm
DONE = {"FINISHED"}


def go(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def layer(which):
    return next(l for l in layers.all() if l.id == which)


def info(name, which=None):
    return next(b for b in layer(which or rig).bones if b["name"] == name)


def turn(name, by, which=None):
    layer(which or rig).bone_set(name, angle=info(name, which)["setup_angle"] + by)


def pick(*names, which=None):
    layers.active = layer(which or rig)
    ops.armature.select_none()
    for name in names:
        layer(which or rig).select_bone(name, extend=True)


def bone(name, head, tail, parent=""):
    ops.armature.select_none()
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent=parent) == DONE


def scene():
    """An arm that bends a drawing, one of its bones showing its own angle, and a finger of a bone layer inside hung from it."""
    global rig, inner, skin
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.auto_freeze_keys = True, False
    doc.frame_current = 0
    assert ops.layer.new_bone() == DONE
    rig = layers.active.id
    bone("Body", (0, -1), (0, 0))
    bone("Up", (0, 0), (1, .2), "Body")
    bone("Fore", (1, .2), (2, 0), "Up")
    bone("Level", (1, .2), (1.4, .6), "Up")
    assert ops.armature.bone_relations_set(bone="Level", inherit_rotation="0") == DONE
    assert ops.layer.new() == DONE
    skin = layers.active.id
    assert ops.layer.move_to_group(group=str(rig)) == DONE
    layer(skin).add_curve([(.1, .3), (1.1, .5), (1.9, .3), (1.9, -.3), (1, -.2), (.1, -.3)], closed=True)
    layers.active = layer(skin)
    ops.mesh.select_all()
    for name in ("Up", "Fore"):
        layer(rig).select_bone(name, extend=name != "Up")
    assert ops.weight.automatic() == DONE
    layers.active = layer(rig)
    assert ops.layer.new_bone() == DONE
    inner = layers.active.id
    if layer(inner).parent != rig:
        assert ops.layer.move_to_group(group=str(rig)) == DONE
    ops.armature.select_none()
    assert ops.armature.bone_add(name="Finger", head_x="2", head_y="0", tail_x="2.4", tail_y=".1", parent="") == DONE
    assert ops.armature.bone_parent_set(bone="Finger", parent="Fore", parent_layer=str(rig)) == DONE


def shown():
    places = [p for which in (rig, inner) for b in layer(which).bones for p in (b["head"][:2], b["tail"][:2])]
    return places + [tuple(p) for p in layer(skin).shown()[0]]


def apart(a, b):
    return max(math.dist(x, y) for x, y in zip(a, b))


def put(name, frame):
    """The saved pose put on `frame`, which has no keys of its own."""
    go(frame)
    ops.armature.select_none()
    ops.mesh.select_none()
    assert ops.poselib.apply(pose=str(next(p["id"] for p in _oanim.poses() if p["name"] == name))) == DONE
    go(frame)
    return shown()


for keep in ("1", "0"):
    scene()
    # A pose of every bone, moved and turned, with points and handles of the drawing moved in it too.
    go(10)
    turn("Up", .5)
    turn("Fore", -.8)
    turn("Level", .3)
    turn("Finger", .4, inner)
    layer(rig).bone_set("Body", position=(.2, -.9), angle=info("Body")["setup_angle"] - .2)
    layers.active = layer(skin)
    ops.mesh.select_none()
    layer(skin).select_points([1, 2])
    layer(skin).move_points((.1, .25))
    doc.frame_current = 10
    go(10)
    pick("Finger", which=inner)
    pick("Body", "Up", "Fore", "Level")
    layers.active = layer(rig)
    layer(skin).select = True
    assert ops.poselib.pose_new(name="Reach") == DONE
    layers.active = layer(skin)
    assert ops.poselib.pose_new(name="Bulge") == DONE
    held = {p["name"]: (len(p["bones"]), p["points"]) for p in _oanim.poses()}
    assert held["Reach"][1] == held["Bulge"][1] == 2 and held["Reach"][0] >= 4 and held["Bulge"][0] == 0, held
    # Another, that becomes the rest.
    go(20)
    turn("Body", .3)
    turn("Up", -.6)
    turn("Fore", 1)
    turn("Finger", 0, inner)
    layer(rig).bone_set("Up", position=(.1, .15))
    layers.active = layer(skin)
    ops.mesh.select_none()
    layer(skin).select_points([1, 2])
    layer(skin).move_points((-.1, -.25))
    go(20)
    other = shown()
    # The points alone over the pose that becomes the rest, then all of it.
    before = [put("Bulge", 40), put("Reach", 60)]
    assert apart(before[0], other) > .2 and apart(before[1], before[0]) > .5, "each shows"
    go(20)
    assert apart(shown(), other) < 1e-5
    layers.active = layer(rig)
    ops.armature.select_none()
    assert ops.armature.apply_pose_as_rest(keep_animation=keep) == DONE
    said = wm.banner_report()[3]
    go(70)
    for name in ("Body", "Up", "Fore", "Level"):
        layer(rig).bone_set(name, position=info(name)["setup_position"], angle=info(name)["setup_angle"])
    turn("Finger", 0, inner)
    after = [put("Bulge", 80), put("Reach", 100)]
    # (Of the drawing the pose's own points: the others are as frame 60 has them now.)
    own = list(range(10)) + [11, 12]
    off = max(apart([a[i] for i in own], [b[i] for i in own]) for a, b in zip(before, after))
    if keep == "1":
        assert off < 1e-3, off
        assert "2 saved poses go with the new rest" in said, said
    else:
        assert off > .1 and "saved pose" not in said, (off, said)

print("poses new rest: ok")
