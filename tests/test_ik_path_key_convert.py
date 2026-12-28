"""A pinned IK End's path: a control point made a key keys its chain there, a key made a control point takes the chain's key away,
and the hand goes on as it did, as on an ordinary bone's path.

Run with:  OpenAnimate --background --python tests/test_ik_path_key_convert.py
"""
import math

import oanim

ops, wm, layers, doc = oanim.ops, oanim.wm, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}


def scene(places, below=None):
    global rig, HAND
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.frame_current = True, 0
    assert ops.layer.new_bone() == DONE
    rig = layers.active
    ops.armature.bone_add(name="arm", head_x="0", head_y="-1", tail_x="1", tail_y="-1", parent="")
    ops.armature.bone_add(name="hand", head_x="1", head_y="-1", tail_x="1.7", tail_y="-1", parent="arm")
    if below:
        below()
    assert ops.armature.ik_end_add(bone="hand") == DONE
    assert ops.armature.ik_pin_set(bone="hand", type="IK_END", to="SCENE") == DONE
    for f, x, y in places:
        doc.frame_current = f
        assert ops.armature.ik_drag(bone="hand", type="IK_END", x=str(x), y=str(y)) == DONE
    doc.frame_current = 12
    ops.armature.select_none()
    rig.select_bone("hand")
    doc.motion_paths = doc.path_all = True
    assert ops.wm.tool_motion_path() == DONE
    HAND = dict(layer=str(rig.id), bone="hand", ik="1")


def hand():
    out = []
    for f in range(1, 34):
        doc.frame_current = f
        out.append(next(b for b in rig.bones if b["name"] == "hand")["tail"][:2])
    doc.frame_current = 12
    return out


def keys():
    return wm.motion_paths()[0]["keys"]


def moved(a, b):
    return max(math.dist(p, q) for p, q in zip(a, b))


# --- A control point, straight on the way or pulled off it, made a key ---
for bend in (False, True):
    scene(((8, 1.2, -.4), (20, .2, .4), (30, -.6, 0)))
    assert ops.anim.motion_path_control_add(frame="24", **HAND) == DONE
    c = wm.motion_path_controls()[0]
    if bend:
        assert ops.anim.motion_path_control_move(frame=str(c["end"]), index="0", x=str(c["at"][0] + .1),
                                                 y=str(c["at"][1] + .25), **HAND) == DONE
    was = hand()
    at = wm.motion_path_controls()[0]["at"]
    assert ops.anim.motion_path_control_to_key(end=str(c["end"]), index="0", **HAND) == DONE
    new = [k for k in keys() if k not in (8, 20, 30)]
    assert len(new) == 1 and not wm.motion_path_controls(), (bend, keys())
    assert moved(was, hand()) < .03, (bend, moved(was, hand()))
    assert math.dist(hand()[new[0] - 1], at) < 1e-3, ("the key is where the control point was", hand()[new[0] - 1], at)
    assert ops.ed.undo() == DONE
    assert keys() == [8, 20, 30] and moved(was, hand()) < 1e-5, bend

# --- A key made a control point ---
scene(((8, 1.2, -.4), (14, .9, .1), (20, .2, .4), (30, -.6, 0)))
was = hand()
assert ops.anim.motion_path_select(frame="14", **HAND) == DONE
assert ops.anim.motion_path_key_to_control() == DONE
assert keys() == [8, 20, 30] and len(wm.motion_path_controls()) == 1, (keys(), wm.motion_path_controls())
assert moved(was, hand()) < .03, moved(was, hand())

# --- A bone below the hand, which Keep Angle turns, keeps its way through both ---
def below():
    out = []
    for f in range(8, 31, 2):
        doc.frame_current = f
        b = next(b for b in rig.bones if b["name"] == "finger")
        out.append(math.degrees(math.atan2(b["tail"][1] - b["head"][1], b["tail"][0] - b["head"][0])))
    doc.frame_current = 12
    return out


def turned(a, b):
    return max(abs(math.remainder(p - q, 360)) for p, q in zip(a, b))


def finger():
    ops.armature.bone_add(name="finger", head_x="1.7", head_y="-1", tail_x="2.1", tail_y="-1", parent="hand")


scene(((8, 1.5, -.8), (14, .4, -.4), (20, 1.5, -.6), (30, 1.2, 0)), below=finger)
was = below()
assert ops.anim.motion_path_select(frame="14", **HAND) == DONE
assert ops.anim.motion_path_key_to_control() == DONE
assert turned(was, below()) < 1.5, ("key to control point", was, below())
c = wm.motion_path_controls()[0]
assert ops.anim.motion_path_control_to_key(end=str(c["end"]), index="0", **HAND) == DONE
assert turned(was, below()) < 1.5, ("and back to a key", was, below())

# --- A finger in a bone layer of its own, and one keyed between the hand's keys: through both, a key on the path and one on the bones ---
PLACES = ((8, 1.5, -.8), (14, .4, -.4), (20, 1.5, -.6), (30, 1.2, 0))


def hung():
    """The finger in a bone layer of its own, hung from the hand."""
    global rig
    outer = rig.id
    ops.layer.select_none()
    assert ops.layer.new_bone() == DONE
    own = layers.active
    assert ops.armature.bone_add(name="finger", head_x="1.7", head_y="-1", tail_x="2.1", tail_y="-1", parent="") == DONE
    if own.parent is None:
        assert ops.layer.move_to_group(group=str(outer)) == DONE
    own = next(l for l in layers.all() if any(b["name"] == "finger" for b in l.bones))
    assert ops.armature.bone_parent_set(bone="finger", parent="hand", parent_layer=str(outer)) == DONE
    rig = layers.active = next(l for l in layers.all() if l.id == outer)


def ways(frames=(8, 14, 17, 20, 30)):
    out = []
    for f in frames:
        doc.frame_current = f
        b = next(b for l in layers.all() if l.type == "BONE" for b in l.bones if b["name"] == "finger")
        out.append(math.degrees(math.atan2(b["tail"][1] - b["head"][1], b["tail"][0] - b["head"][0])))
    doc.frame_current = 12
    return out


for own, on_17 in ((True, False), (True, True), (False, True)):
    def start():
        scene(PLACES, below=hung if own else finger)
        if on_17:
            doc.frame_current = 17
            of = next(l for l in layers.all() if l.type == "BONE" and any(b["name"] == "finger" for b in l.bones))
            of.bone_set("finger", angle=next(b for b in of.bones if b["name"] == "finger")["angle"] + .5)
            doc.frame_current = 18
        doc.frame_current = 12
        layers.active = rig
        return ways()

    was = start()
    held = [i for i in range(5) if on_17 or i != 2]
    same = lambda a, b, which=range(5): max(abs(math.remainder(a[i] - b[i], 360)) for i in which)
    assert ops.anim.motion_path_select(frame="14", **HAND) == DONE
    assert ops.anim.motion_path_key_to_control() == DONE
    assert same(was, ways(), held) < .1, ("key to control point", own, on_17, was, ways())
    c = wm.motion_path_controls()[0]
    assert ops.anim.motion_path_control_to_key(end=str(c["end"]), index="0", **HAND) == DONE
    assert same(was, ways()) < .1, ("and back to a key", own, on_17, was, ways())
    for how in ("path", "bones", "row", "button"):
        was = start()
        shown = ways((16,))[0]
        doc.frame_current = 16
        layers.active = rig
        ops.armature.select_none()
        if how == "path":
            assert ops.anim.motion_path_key_add(frame="16", **HAND) == DONE
        elif how == "bones":
            rig.select_bone("hand")
            assert ops.anim.keyframe_insert() == DONE
        elif how == "row":
            doc.frame_current = 12
            assert ops.anim.keys_insert(frame="16", layers=str(rig.id), path='bones["arm"].angle') == DONE
        else:
            assert ops.anim.keyframe_toggle(layer=str(rig.id), paths='bones["arm"].angle|bones["hand"].angle') == DONE
        now = ways()
        assert same(was, now, held) < .1, (how, own, on_17, was, now)
        assert abs(math.remainder(shown - ways((16,))[0], 360)) < .1, (how, own, on_17, shown, ways((16,)))

print("ik path key convert: ok")
