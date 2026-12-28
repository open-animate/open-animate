"""A hand pinned by its IK End doesn't ride the sway of a spring its arm hangs from: not between the arm's keys, nor on them.

Run with:  OpenAnimate --background --python tests/test_pinned_hand_spring.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
DONE = {"FINISHED"}
FRAMES = range(0, 21)


def bone(layer, name, head, tail, parent=""):
    layers.active = layers[layer]
    ops.armature.select_none()
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent=parent) == DONE


def scene(inner, freeze, end="Fore"):
    """Hips, a chest on a spring and an arm, its hand pinned to the scene, well within its reach: in one bone layer, or the arm
    in one inside. The hips swing. `end`: "Hand" for an arm of three bones. Gives the arm's bone layer's name."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.auto_key_mode, doc.auto_freeze_keys = True, "ADD_REPLACE", freeze
    doc.frame_current = 0
    ops.layer.select_none()
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Body"
    bone("Body", "Hips", (0, -.6), (0, 0))
    bone("Body", "Chest", (0, 0), (0, .6), "Hips")
    arm = "Body"
    if inner:
        arm = "Arm"
        layers.active = layers["Body"]
        assert ops.layer.new_bone() == DONE
        layers.active.name = arm
        if layers[arm].parent is None:
            assert ops.layer.move_to_group(group=str(layers["Body"].id)) == DONE
    bone(arm, "Up", (0, .6), (.6, 1.), "" if inner else "Chest")
    if inner:
        assert ops.armature.bone_parent_set(bone="Up", parent="Chest", parent_layer=str(layers["Body"].id)) == DONE
    bone(arm, "Fore", (.6, 1.), (1., .5), "Up")
    if end == "Hand":
        bone(arm, "Hand", (1., .5), (1.2, .3), "Fore")
    if not inner:
        assert ops.armature.ik_base_add(bone="Chest") == DONE
    assert ops.armature.ik_end_add(bone=end) == DONE
    assert ops.armature.ik_pin_set(bone=end, type="IK_END", to="SCENE") == DONE
    layers.active = layers["Body"]
    assert ops.armature.constraint_add(type="DYNAMICS", bone="Chest") == DONE
    for frame, by in ((5, .2), (10, -.15)):
        doc.frame_current = frame
        layers["Body"].bone_set("Hips", angle=rest("Body", "Hips") + by)
    return arm


def rest(layer, name):
    return next(b for b in layers[layer].bones if b["name"] == name)["setup_angle"]


def ends(layer, name):
    b = next(b for b in layers[layer].bones if b["name"] == name)
    return [layers[layer].to_document(b[e][:2]) for e in ("head", "tail")]


def pick(layer, *names):
    layers.active = layers[layer]
    ops.armature.select_none()
    for name in names:
        layers[layer].select_bone(name, extend=True)


def shown(arm, spring):
    """The hand and the chest's tip on every frame, the spring on or off."""
    at = next(i for i, c in enumerate(layers["Body"].bone_constraints("Chest")) if c["type"] == "DYNAMICS")
    layers["Body"].bone_constraint_set("Chest", at, enabled=spring)
    here, out = doc.frame_current, {}
    for frame in FRAMES:
        doc.frame_current = frame
        up, fore = ends(arm, "Up"), ends(arm, "Fore")
        out[frame] = fore[1], ends("Body", "Chest")[1], math.dist(up[0], fore[1]) < (math.dist(*up) + math.dist(*fore)) * .995
    layers["Body"].bone_constraint_set("Chest", at, enabled=True)
    doc.frame_current = here
    return out


def keyed(arm):
    return {k["frame"] for name in ("Up", "Fore") for k in layers[arm].keyframes(f'bones["{name}"].angle')} - {0}


def no_sway(arm, words):
    """The hand is where it is with no spring; how many of the arm's keys the spring sways the chest on."""
    on, off = shown(arm, True), shown(arm, False)
    for frame in FRAMES:
        if on[frame][2] and off[frame][2]:
            assert math.dist(on[frame][0], off[frame][0]) < 1e-3, (words, frame, on[frame][0], off[frame][0])
    return sum(math.dist(on[frame][1], off[frame][1]) > .01 for frame in keyed(arm))


swayed = {False: 0, True: 0}
for inner in (False, True):
    for freeze in (False, True):
        for mode in ("ON", "OFF", "REPLACE"):
            for keys in ((), ((8, "Fore", .3),), ((8, "Up", .2), (16, "Fore", -.25))):
                arm = scene(inner, freeze)
                for frame, name, by in keys:
                    doc.frame_current = frame
                    layers[arm].bone_set(name, angle=rest(arm, name) + by)
                words = inner, freeze, mode, keys
                swayed[inner] += no_sway(arm, words)
                # The body moved: the hand stays where it showed, there and as the frame is come back to.
                for frame, picked in ((8, "Hips"), (13, "Chest")):
                    doc.frame_current = frame
                    doc.auto_key, doc.auto_key_mode = mode != "OFF", "REPLACE" if mode == "REPLACE" else "ADD_REPLACE"
                    pick("Body", picked)
                    hand = ends(arm, "Fore")[1]
                    assert ops.armature.rotate(angle="3", without_children="0") == DONE
                    assert math.dist(hand, ends(arm, "Fore")[1]) < 1e-3, (words, frame, picked, hand, ends(arm, "Fore")[1])
                    if mode == "ON":
                        doc.frame_current = 0
                        doc.frame_current = frame
                        assert math.dist(hand, ends(arm, "Fore")[1]) < 1e-3, (words, frame, picked, "come back to")
                    swayed[inner] += no_sway(arm, (words, frame, picked))
                # The arm itself, turned: the hand shows where it is once the turn is keyed.
                doc.auto_key, doc.auto_key_mode = True, "ADD_REPLACE"
                doc.frame_current = 7
                pick(arm, "Fore")
                hand, during = ends(arm, "Fore")[1], []
                assert oanim.wm.bone_rotate_drag([4, 9], during=lambda _: during.append(ends(arm, "Fore")[1]))
                assert math.dist(hand, during[-1]) > .02, (words, hand, during)
                doc.frame_current = 0
                doc.frame_current = 7
                assert math.dist(during[-1], ends(arm, "Fore")[1]) < 1e-3, (words, during[-1], ends(arm, "Fore")[1])
assert min(swayed.values()) > 20, swayed

# --- With Auto-Freeze Keys on, an edit of the body on one frame leaves an arm of three bones in a bone layer inside bent as it was on
# its other poses: read with the spring's sway, it was bent anew there, its hand on the pin but its elbow elsewhere.
UPPER = ("Up", "Fore", "Hand")


def at_rest_of_springs(arm, frames):
    """The arm's bones on `frames` with no spring: what its keys and its pin make."""
    at = next(i for i, c in enumerate(layers["Body"].bone_constraints("Chest")) if c["type"] == "DYNAMICS")
    layers["Body"].bone_constraint_set("Chest", at, enabled=False)
    here, out = doc.frame_current, {}
    for frame in frames:
        doc.frame_current = frame
        out[frame] = [p for name in UPPER for p in ends(arm, name)]
    layers["Body"].bone_constraint_set("Chest", at, enabled=True)
    doc.frame_current = here
    return out


for on, name, by in ((5, "Fore", .15), (10, "Fore", .165), (10, "Up", -.107)):
    for frame, picked in ((7, "Hips"), (7, "Chest"), (16, "Chest")):
        arm = scene(True, True, "Hand")
        doc.frame_current = on
        layers[arm].bone_set(name, angle=rest(arm, name) + by)
        others = [f for f in (5, 10) if f != frame]
        was = at_rest_of_springs(arm, others)
        doc.frame_current = frame
        pick("Body", picked)
        assert ops.armature.rotate(angle="4", without_children="0") == DONE
        now = at_rest_of_springs(arm, others)
        for f in others:
            off = max(math.dist(p, q) for p, q in zip(was[f], now[f]))
            assert off < 1e-3, ("bent anew", on, name, frame, picked, f, off)

# --- Baked, the motion is what the springs made it.
for inner in (False, True):
    arm = scene(inner, False)
    doc.frame_current = 8
    layers[arm].bone_set("Fore", angle=rest(arm, "Fore") + .3)
    was = shown(arm, True)
    layers.active = layers["Body"]
    assert ops.armature.dynamics_bake() == DONE
    for frame in FRAMES:
        doc.frame_current = frame
        for got, before in ((ends(arm, "Fore")[1], was[frame][0]), (ends("Body", "Chest")[1], was[frame][1])):
            assert math.dist(got, before) < 2e-3, (inner, frame, got, before)

print("pinned hand, sprung body: ok")
