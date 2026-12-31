"""An arm whose hand is held by its pin while the body moves goes on from where it shows as it is moved by hand between its own keys, or
with none: G, R, S, a drag of the bone and the Transform tool's box by a hair move it by a hair, where the whole arm sprang to where
its bones' own values put it. The other frames stay as they showed. In one bone layer and with the arm in one inside; with Auto Keying
off too, where the arm is keyed.

Run with:  OpenAnimate --background --python tests/test_pinned_arm_moved_from_shown.py
"""
import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
arm = ops.armature
DONE = {"FINISHED"}
END = 20


def named(name):
    return next(l for l in layers.all() if l.name == name)


def bone(name):
    return next(b for l in layers.all() if l.type == "BONE" for b in l.bones if b["name"] == name)


def rig(inside, keyed):
    """The hips turned on 5 and 12 under an arm pinned to the scene, itself keyed on the frames in `keyed`."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.frame_current, doc.frame_end = True, 0, END
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Body"
    own = "Arm" if inside else "Body"
    if inside:
        assert ops.layer.new_bone() == DONE
        layers.active.name = "Arm"
        if layers.active.parent is None:
            assert ops.layer.move_to_group(group=str(named("Body").id)) == DONE
    for layer, name, head, tail, parent in (("Body", "hips", (0, 0), (0, .8), ""), (own, "up", (.2, .9), (.9, .6), "" if inside else "hips"),
                                            (own, "lo", (.9, .6), (1.4, 1.), "up")):
        layers.active = named(layer)
        assert arm.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                            parent=parent) == DONE
        if inside and name == "up":
            assert arm.bone_parent_set(bone="up", parent="hips", parent_layer=str(named("Body").id)) == DONE
        arm.select_none()
    layers.active = named(own)
    if not inside:
        assert arm.ik_base_add(bone="hips") == DONE
    assert arm.ik_end_add(bone="lo") == DONE
    assert arm.ik_pin_set(bone="lo", type="IK_END", to="SCENE") == DONE
    for frame in keyed:
        doc.frame_current = frame
        for name, turn in (("up", .03), ("lo", .05)):
            named(own).bone_set(name, angle=bone(name)["setup_angle"] + turn * frame)
    for frame, turn in ((5, .2), (12, -.17)):
        doc.frame_current = frame
        named("Body").bone_set("hips", angle=bone("hips")["setup_angle"] + turn)
    return named(own)


def ends(layer):
    return [tuple(layer.to_document(bone(name)["tail"][:2])) for name in ("up", "lo")]


def shown(layer):
    out = {}
    for frame in range(1, END + 1):
        doc.frame_current = frame
        out[frame] = ends(layer)
    return out


def dragged(name):
    x, y = bone(name)["tail"][:2]
    return arm.bone_drag(bone=name, part="TIP", x=repr(x), y=repr(y), to_x=repr(x + .001), to_y=repr(y + .001))


MOVES = {"R": lambda name: arm.rotate(angle=".1"), "G": lambda name: arm.translate(move_x=".001", move_y=".001"),
         "S": lambda name: arm.resize(scale="1.001"), "drag": dragged,
         "box": lambda name: arm.transform(origin_x="0", origin_y="0", angle=".1")}
for inside in (True, False):
    for keyed in ((), (8,), (3, 8)):
        for auto_key in (True, False) if keyed else (True,):
            for name in ("lo", "up"):
                for what, move in MOVES.items():
                    layer = rig(inside, keyed)
                    before = shown(layer)
                    doc.frame_current = 5
                    layers.active = layer
                    arm.select_none()
                    layer.select_bone(name)
                    doc.auto_key = auto_key
                    case = (inside, keyed, "Auto Keying" if auto_key else "off", name, what)
                    assert move(name) == DONE, case
                    now = ends(layer)
                    assert max(map(math.dist, before[5], now)) < .01, (case, before[5], now)
                    if auto_key:
                        after = shown(layer)
                        far = max((round(max(map(math.dist, before[f], after[f])), 4), f) for f in after)
                        assert far[0] < .01, (case, "farthest off, on frame", far)

print("a pinned arm moved from where it shows: ok")
