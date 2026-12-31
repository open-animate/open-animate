"""Keep Animation where keys are played over (a Cycle on the last one): what the Cycle key holds shows only on the frames before it,
and goes with the rest; and what is given keys of its own to look the same plays over with what it makes up for.

Run with:  OpenAnimate --background --python tests/test_keep_animation_cycle.py
"""

import math

import oanim

ops, doc, layers, wm = oanim.ops, oanim.data.document, oanim.data.layers, oanim.wm
DONE = {"FINISHED"}
POSE = -1
FRAMES = (POSE, 1, 3, 5, 7, 9, 10, 11, 12, 13, 14, 15, 16, 18, 20, 22, 25, 28, 30, 35, 41)
UP, FORE = 'bones["Up"].angle', 'bones["Fore"].angle'


def named(name):
    return next(l for l in layers.all() if l.name == name)


def go(frame):
    doc.frame_current = max(frame, 0) + 1
    doc.frame_current = max(frame, 0)
    if frame <= 0:
        wm.set_edit_mode("POSE" if frame == POSE else "EDIT")


def turn(name, frame, by):
    go(frame)
    rest = next(b for b in named("Rig").bones if b["name"] == name)["setup_angle"]
    named("Rig").bone_set(name, angle=rest + by)


def arm(fore=(-.1, .4, -.5, -.1), last=.2):
    """Up and Fore, keyed on 0 (its pose), 5, 10 and 15, `last` where Up arrives on 15; `fore` None, that has no keys."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.auto_freeze_keys = True, False
    go(0)
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Rig"
    for name, x, parent in (("Up", 0, ""), ("Fore", 1, "Up")):
        ops.armature.select_none()
        assert ops.armature.bone_add(name=name, head_x=str(x), head_y="0", tail_x=str(x + 1), tail_y="0", parent=parent) == DONE
    for i, frame in enumerate((POSE, 5, 10, 15)):
        turn("Up", frame, (.2, .6, -.3, last)[i])
        if fore:
            turn("Fore", frame, fore[i])


def cycle(layer, paths, **how):
    for path in paths:
        named(layer).keyframe_set(path, 15, interp="CYCLE", **how)


def tips():
    out = {}
    for frame in FRAMES:
        go(frame)
        out[frame] = next(b for b in named("Rig").bones if b["name"] == "Fore")["tail"][:2]
    return out


# --- Inherit Rotation let go of: the arm shows as it did on every frame, before the Cycle key, on it and as it plays over -------
for what, make, paths, how in (
        ("both", {}, (UP, FORE), {}),
        ("both, from the second key", {}, (UP, FORE), {"cycle_back": 10}),
        ("arriving elsewhere than they start over from", {"fore": (-.1, .4, -.5, .4), "last": .7}, (UP, FORE), {}),
        ("the parent, its child without keys", {"fore": None}, (UP,), {}),
        ("the parent, from the second key", {"fore": None}, (UP,), {"cycle_back": 10}),
        ("the parent, its child still", {"fore": (.3, .3, .3, .3)}, (UP,), {})):
    arm(**make)
    cycle("Rig", paths, **how)
    was = tips()
    go(0)
    layers.active = named("Rig")
    assert ops.armature.bone_relations_set(bone="Fore", inherit_rotation="0", keep_animation="1") == DONE
    now = tips()
    for frame in FRAMES:
        assert math.dist(was[frame], now[frame]) < 1e-3, (what, frame, was[frame], now[frame])
    assert named("Rig").keyframes(FORE)[-1]["interp"] == "CYCLE", (what, named("Rig").keyframes(FORE))

# (One whose picture doesn't play over gets no Cycle: Up is keyed again after, and Fore has keys of its own till then.)
arm(fore=None)
cycle("Rig", (UP,))
turn("Up", 28, .9)
was = tips()
go(0)
layers.active = named("Rig")
assert ops.armature.bone_relations_set(bone="Fore", inherit_rotation="0", keep_animation="1") == DONE
now = tips()
assert all(math.dist(was[f], now[f]) < 1e-3 for f in (POSE, 5, 10, 15, 28, 30, 41)), (was, now)
assert all(k["interp"] != "CYCLE" for k in named("Rig").keyframes(FORE)), named("Rig").keyframes(FORE)

# --- Drawings bent by bones that loop: the points' keys that make up for the change play over with them -------------------------
LOOKED = (POSE, 1, 3, 5, 8, 10, 13, 14, 15, 16, 18, 20, 23, 25, 28, 30, 35, 40)


def ring(names, keyed=False):
    """Art on the bones, weighted, its bones looping; `keyed`, with Location and Rotation keys of its own that loop alike."""
    ops.layer.select_none()
    layers.active = named("Rig")
    assert ops.layer.new() == DONE
    layers.active.name = "Art"
    named("Art").add_curve([(1.3, -.2), (1.8, -.2), (1.8, .3), (1.3, .3)], closed=True, fill=True)
    if named("Art").parent is None:
        assert ops.layer.move_to_group(group=str(named("Rig").id)) == DONE
    layers.active = named("Art")
    assert ops.weight.automatic() == DONE
    if keyed:
        for frame, by in ((POSE, 10), (5, -20), (10, 30), (15, 10)):
            go(frame)
            named("Art").rotation = by
            named("Art").location_x = by / 100
    cycle("Rig", names)
    if keyed:
        cycle("Art", ("rotation", "position"))


def drawn():
    out = {}
    for frame in LOOKED:
        go(frame)
        out[frame] = [named("Art").to_document(p[:2]) for p in named("Art").shown()[0]]
    return out


def apart(a, b):
    return max(math.dist(p, q) for p, q in zip(a, b))


def rested():
    go(5)
    layers.active = named("Rig")
    ops.armature.select_none()
    assert ops.armature.apply_pose_as_rest(keep_animation="1") == DONE


def weighed():
    go(0)
    named("Rig").select_bone("Up")
    layers.active = named("Art")
    named("Art").select_points([0, 1])
    assert ops.weight.assign(weight="1", keep_animation="1") == DONE


for what, change, keyed in (("rest", rested, True), ("weights", weighed, False), ("weights, keyed itself", weighed, True)):
    arm()
    ring((UP, FORE), keyed)
    was = drawn()
    change()
    now = drawn()
    for frame in LOOKED:
        # On what is keyed, each time round; between its keys as the first time.
        if frame % 5 == 0 or frame == POSE:
            assert apart(was[frame], now[frame]) < 2e-3, (what, frame, was[frame], now[frame])
        if frame > 15:
            first = frame % 15 or POSE
            assert first not in now or apart(now[first], now[frame]) < 1e-4, (what, frame, now[first], now[frame])
    assert apart(was[5], was[10]) > .1

# --- A layer a bone moves whole given another bone, another end of it or none: its own keys that make up for that play over too ----
def whole(names, keyed=False, **how):
    """Art moved whole by Fore, the bones `names` looping; `keyed`, with Location and Rotation keys of its own that loop alike."""
    ops.layer.select_none()
    layers.active = named("Rig")
    assert ops.layer.new() == DONE
    layers.active.name = "Art"
    named("Art").add_curve([(1.3, -.2), (1.8, -.2), (1.8, .3), (1.3, .3)], closed=True, fill=True)
    if named("Art").parent is None:
        assert ops.layer.move_to_group(group=str(named("Rig").id)) == DONE
    go(0)
    layers.active = named("Art")
    assert ops.layer.parent_bone_set(bone="Fore", deform="LAYER") == DONE
    if keyed:
        for frame, by in ((POSE, 10), (5, -20), (10, 30), (15, 10)):
            go(frame)
            named("Art").rotation = by
            named("Art").location_x = by / 100
    cycle("Rig", names, **how)
    if keyed:
        cycle("Art", ("rotation", "position"), **how)
    go(0)
    layers.active = named("Art")


def corners():
    out = {}
    for frame in LOOKED:
        go(frame)
        out[frame] = [named("Art").to_document(p[:2]) for p in named("Art").points]
    return out


for what, make, names, keyed, how, to in (
        ("another", {}, (UP, FORE), False, {}, {"bone": "Up"}),
        ("another, from the second key", {}, (UP, FORE), False, {"cycle_back": 10}, {"bone": "Up"}),
        ("another, arriving elsewhere", {"fore": (-.1, .4, -.5, .4), "last": .7}, (UP, FORE), False, {}, {"bone": "Up"}),
        ("another, keyed itself", {}, (UP, FORE), True, {}, {"bone": "Up"}),
        ("another, keyed itself, arriving elsewhere", {"fore": (-.1, .4, -.5, .4), "last": .7}, (UP, FORE), True, {}, {"bone": "Up"}),
        ("none", {}, (UP, FORE), False, {}, {"bone": ""}),
        ("none, one looping, the other without keys", {"fore": None}, (UP,), False, {}, {"bone": ""}),
        ("the other end", {}, (UP, FORE), False, {}, {"bone": "Up", "attached_to": "TAIL", "turn": "HALF"})):
    arm(**make)
    whole(names, keyed, **how)
    was = corners()
    go(0)
    layers.active = named("Art")
    assert ops.layer.parent_bone_set(keep_animation="1", **to) == DONE
    now = corners()
    for frame in LOOKED:
        # On what is keyed, each time round; between its keys as the first time.
        if frame % 5 == 0 or frame == POSE:
            assert apart(was[frame], now[frame]) < 2e-3, (what, frame, was[frame], now[frame])
        first = (frame - 5) % 10 + 5 if how else frame % 15 or POSE
        assert frame <= 15 or first not in now or apart(now[first], now[frame]) < 1e-3, (what, frame, now[first], now[frame])
    # (Next to where they start over, near where it was, as near as between other keys.)
    assert apart(was[14], now[14]) < .1, (what, was[14], now[14])
    assert named("Art").keyframes("rotation")[-1]["interp"] == "CYCLE", (what, named("Art").keyframes("rotation"))

# (One moved by something keyed again after gets no Cycle, and shows as it did on what is keyed.)
arm()
whole((FORE,))
turn("Up", 28, .9)
was = corners()
go(0)
layers.active = named("Art")
assert ops.layer.parent_bone_set(bone="", keep_animation="1") == DONE
now = corners()
assert all(apart(was[f], now[f]) < 2e-3 for f in (POSE, 5, 10, 15)), (was, now)
assert all(k["interp"] != "CYCLE" for k in named("Art").keyframes("rotation")), named("Art").keyframes("rotation")

print("test_keep_animation_cycle: OK")
