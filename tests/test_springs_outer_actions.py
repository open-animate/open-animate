"""Dynamics on bones in a bone layer inside another: the spring swings by what the outer one's knob or turning bone does with the
bones (or the whole layer) inside, as it does where all of them are in one. And baked with an action open, the word about the
other timelines is given for a spring in there too.

Run with:  OpenAnimate --background --python tests/test_springs_outer_actions.py
"""

import math
import os
import tempfile

import oanim

ops, doc, layers, wm = oanim.ops, oanim.data.document, oanim.data.layers, oanim.wm
FIN = {'FINISHED'}
FRAMES = (2, 4, 6, 8, 10, 12, 16, 24, 40)


def new():
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0


def rig(name, inside=None):
    if inside:
        layers.active = layers[inside]
    else:
        ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    made = layers.active
    made.name = name
    if inside and (made.parent is None or made.parent.name != inside):
        assert ops.layer.move_to_group(group=str(layers[inside].id)) == FIN
    layers.active = layers[name]


def bone(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent=parent) == FIN
    ops.armature.select_none()


def main():
    assert ops.anim.action_set(name="") == FIN
    doc.frame_current = 0


def arm(holds):
    layers.active = layers[holds]
    bone("Arm", (0, 0), (1, 0))
    bone("Hand", (1, 0), (1.6, 0), "Arm")
    assert ops.armature.constraint_add(type="DYNAMICS", bone="Hand") == FIN


def action_of(driver):
    """Opens the action the bone K plays, on the frame where it is played whole."""
    layers.active = layers["Body"]
    ops.armature.select_none()
    layers["Body"].select_bone("K")
    if driver == "knob":
        assert ops.armature.controller_action_new(side="RIGHT") == FIN
    else:
        assert ops.armature.bone_turn_action_new(direction="CCW") == FIN
    doc.frame_current = 10


def drive(driver):
    for doc.frame_current, by in ((4, 0), (8, 1), (60, 1)):
        layers["Body"].bone_set("K", **({"knob": (10 * by + .001, 0)} if driver == "knob" else {"angle": 1.5 * by + .0001}))
    doc.frame_current = 0


def hand(holds):
    out = {}
    for f in FRAMES:
        doc.frame_current = f
        found = next(b for b in layers[holds].bones if b["name"] == "Hand")
        out[f] = [v for end in ("head", "tail") for v in layers[holds].to_document(found[end])]
    doc.frame_current = 0
    return out


def apart(a, b):
    return max(math.dist(a[f], b[f]) for f in a)


def knob(driver):
    layers.active = layers["Body"]
    bone("K", (3, 2), (3.3, 2))
    if driver == "knob":
        layers["Body"].select_bone("K")
        assert ops.armature.bone_convert(type="CONTROLLER_2D") == FIN


# --- The bones inside turned by it
for driver in ("knob", "turn"):
    seen = []
    for holds in ("Body", "Arm"):
        new()
        rig("Body")
        knob(driver)
        if holds == "Arm":
            rig("Arm", "Body")
        arm(holds)
        action_of(driver)
        layers[holds].bone_set("Arm", angle=1.0)
        main()
        drive(driver)
        seen.append(hand(holds))
    # (It does swing: it goes on after the arm has stopped.)
    assert math.dist(seen[0][10], seen[0][40]) > .05, (driver, seen[0])
    assert apart(*seen) < .01, (driver, seen)

    # (The bone that drives it keyed another way: worked out again.)
    was = seen[1]
    doc.frame_current = 8
    layers["Body"].bone_set("K", **({"knob": (5, 0)} if driver == "knob" else {"angle": .7}))
    now = hand("Arm")
    assert apart(was, now) > .05, (driver, now)
    path = os.path.join(tempfile.mkdtemp(prefix="oanim_springs_outer_"), "rig.oanim")
    assert ops.wm.save_copy(filepath=path) == FIN and ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN
    assert apart(hand("Arm"), now) < 1e-3, (driver, now, hand("Arm"))

# --- The whole layer inside turned by it: as the same turn keyed
seen = []
for keyed in (True, False):
    new()
    rig("Body")
    knob("knob")
    rig("Arm", "Body")
    arm("Arm")
    if keyed:
        for doc.frame_current, by in ((4, 0), (8, 1), (60, 1)):
            layers["Arm"].rotation = 50 * by + .00001
        doc.frame_current = 0
    else:
        action_of("knob")
        layers["Arm"].rotation = 50
        main()
        drive("knob")
    seen.append(hand("Arm"))
assert apart(*seen) < .005, seen

# --- Baked in an action: a word about the other timelines, wherever the spring is
# (inside: hung from a bone around it, or its bone layer in a group carried by one)
for inside in ("", "hung", "carried"):
    new()
    rig("Rig")
    bone("Arm", (0, 0), (1, 0))
    holds = "Rig"
    if inside:
        holds = "Sub"
        rig("Sub", "Rig")
    bone("Hand", (1, 0), (1.6, 0), "" if inside else "Arm")
    if inside == "hung":
        assert ops.armature.bone_parent_set(bone="Hand", parent="Arm", parent_layer=str(layers["Rig"].id)) == FIN
    assert ops.armature.constraint_add(type="DYNAMICS", bone="Hand") == FIN
    if inside == "carried":
        ops.layer.select_none()
        layers.active = layers["Sub"]
        assert ops.layer.group() == FIN and ops.layer.parent_bone_set(bone="Arm") == FIN
    for doc.frame_current, angle in ((5, .8), (12, -.4)):
        layers["Rig"].bone_set("Arm", angle=angle)
    doc.frame_current = 0
    layers.active = layers["Rig"]
    assert ops.anim.action_new(name="Act") == FIN
    doc.frame_current = 8
    layers["Rig"].bone_set("Arm", angle=.7)
    doc.frame_current = 2
    layers.active = layers["Rig"]
    ops.armature.select_all()
    assert ops.armature.dynamics_bake(all="1") == FIN
    said = str(wm.banner_report())
    assert "stop" in said, (inside, said)

# --- A chain with a pinned IK End, hung from a bone around it that an action turns: its spring points the same way on a frame gone
# to straight after opening as when played to
new()
rig("Body")
bone("Shoulder", (-1.5, 0), (-1, .2))
bone("K", (1, 3), (1.4, 3))
rig("Arm", "Body")
bone("A", (-1, .2), (0, .8))
bone("B", (0, .8), (.9, .2), "A")
bone("C", (.9, .2), (1.4, .3), "B")
assert ops.armature.bone_parent_set(bone="A", parent="Shoulder", parent_layer=str(layers["Body"].id)) == FIN
assert ops.armature.ik_end_add(bone="B") == FIN
assert ops.armature.ik_pin_set(bone="B", type="IK_END", to="SCENE") == FIN
assert ops.armature.constraint_add(type="DYNAMICS", bone="C") == FIN
layers.active = layers["Body"]
ops.armature.select_none()
layers["Body"].select_bone("K")
assert ops.armature.bone_turn_action_new(direction="CCW") == FIN
doc.frame_current = 10
layers["Body"].bone_set("Shoulder", angle=next(b for b in layers["Body"].bones if b["name"] == "Shoulder")["angle"] + .7)
main()
for doc.frame_current, angle in ((5, .3), (10, 0), (16, .33)):
    layers["Body"].bone_set("K", angle=angle)
doc.frame_current = 0


def way():
    c = next(b for b in layers["Arm"].bones if b["name"] == "C")
    return math.degrees(math.atan2(c["tail"][1] - c["head"][1], c["tail"][0] - c["head"][0]))


played = {}
for f in range(21):
    doc.frame_current = f
    played[f] = way()
assert max(played.values()) - min(played.values()) > 5, played
with tempfile.TemporaryDirectory() as folder:
    path = os.path.join(folder, "pinned.oanim")
    for opened_on in (0, 16):
        doc.frame_current = opened_on
        assert ops.wm.save_as_mainfile(filepath=path) == FIN
        for f in (3, 5, 10, 16, 20):
            assert ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN
            doc = oanim.data.document
            doc.frame_current = 0
            way()
            doc.frame_current = f
            assert abs(math.remainder(way() - played[f], 360)) < .5, (opened_on, f, way(), played[f])

print("test_springs_outer_actions: all passed")
