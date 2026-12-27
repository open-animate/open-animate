"""A bone group hung from a bone of the bone group around it, that one moved by a spring, a Follow Point, a shape it is
kept in or an eye it looks with: the first time a frame is worked out it hangs where that bone went, groups in groups too,
as an export and a motion path work each frame out only once. And springs on such a bone swing from where each frame has it.

Run with:  OpenAnimate --background --python tests/test_hung_bones_first_look.py
"""

import json
import math
import os
import tempfile

import _oanim
import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
FIN = {'FINISHED'}
PATH = os.path.join(tempfile.mkdtemp(), "hung.oanim")
FRAMES = (3, 12, 8, 17, 5, 26, 9)


def group(name, inside=None):
    doc.frame_current = 0
    ops.layer.select_none()
    if inside:
        layers.active = layers[inside]
    assert ops.layer.new_bone() == FIN
    made = layers.active
    made.name = name
    if (made.parent.name if made.parent else None) != inside:
        assert ops.layer.move_to_group(group=str(layers[inside].id) if inside else "0") == FIN
    layers.active = layers[name]


def bone(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]),
                                 tail_y=str(tail[1]), parent=parent) == FIN
    ops.armature.select_none()


def square(inside, name, x, y, size, on=None):
    layers.active = layers[inside]
    assert ops.layer.new() == FIN
    made = layers.active
    made.name = name
    made.add_curve([(x, y), (x + size, y), (x + size, y + size), (x, y + size)], closed=True, fill=True)
    if made.parent is None or made.parent.name != inside:
        assert ops.layer.move_to_group(group=str(layers[inside].id)) == FIN
    layers.active = layers[name]
    if on:
        assert ops.layer.parent_bone_set(bone=on) == FIN
    return layers[name]


def constrain(rig, bone_name, kind, **settings):
    layers.active = layers[rig]
    assert ops.armature.constraint_add(type=kind, bone=bone_name) == FIN
    at = [i for i, c in enumerate(layers[rig].bone_constraints(bone_name)) if c["type"] == kind][-1]
    if settings:
        layers[rig].bone_constraint_set(bone_name, at, **settings)


def keys(rig, bone_name, **channels):
    for channel, values in channels.items():
        for frame, value in values:
            doc.frame_current = frame
            layers[rig].bone_set(bone_name, **{channel: value})
    doc.frame_current = 0


def hang(name, outer, bone_name, at):
    """Bone group `name` inside `outer`, hung from the end of its bone `bone_name`, with a square on it."""
    group(name, outer)
    bone("Root", at, (at[0] + 0.5, at[1]))
    bone("Tip", (at[0] + 0.5, at[1]), (at[0] + 1.0, at[1]), "Root")
    assert ops.armature.bone_parent_set(bone="Root", parent=bone_name, parent_layer=str(layers[outer].id)) == FIN
    square(name, name + " Square", at[0], at[1], 0.2, "Root")


def new_file():
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.auto_key = True


def arm(name="A", inside=None, at=(0, 0)):
    group(name, inside)
    bone("Arm", at, (at[0] + 0.6, at[1]))
    bone("Hand", (at[0] + 0.6, at[1]), (at[0] + 1.2, at[1]), "Arm")


SWING = ((8, 1.0), (16, -0.4))


def pupil(rig, on, x, y, shape_name):
    """A bone kept in a square that goes with `on`, its keys pulling it out of there."""
    square(rig, shape_name, x, y, 0.6, on)
    layers.active = layers[rig]
    bone("Pupil", (x + 0.3, y + 0.3), (x + 0.35, y + 0.3), on)
    square(rig, shape_name + " Dot", x + 0.25, y + 0.25, 0.1, "Pupil")
    constrain(rig, "Pupil", "LIMIT_SHAPE", shape_layer=shape_name, affect_transform=False, fit="WHOLE")
    keys(rig, "Pupil", position=((6, (0.6, 0.2)), (12, (-0.5, 0.4))))


def spring():
    arm()
    keys("A", "Arm", angle=SWING)
    constrain("A", "Hand", "DYNAMICS")
    return "Hand", (1.2, 0)


def limit():
    arm()
    keys("A", "Arm", angle=SWING)
    pupil("A", "Hand", 0.7, 0.0, "White")
    return "Pupil", (1.05, 0.3)


def look_at():
    limit()
    layers.active = layers["A"]
    bone("Target", (3, 0), (3.3, 0))
    constrain("A", "Pupil", "LOOK_AT", target="Target", shape_layer="White")
    keys("A", "Target", position=((6, (0.6, 2)), (12, (-5, 0.4))))
    return "Pupil", (1.05, 0.3)


def body():
    """A body bending a drawing through a cage."""
    group("Body")
    bone("Lower", (-1, -2), (0, -2))
    bone("Upper", (0, -2), (1, -2), "Lower")
    layers.active = layers["Body"]
    assert ops.layer.new() == FIN
    layers.active.name = "Cage"
    layers["Cage"].add_curve([(-1, -2.3), (1, -2.3), (1, -1.7), (-1, -1.7)], closed=True, fill=True)
    if layers["Cage"].parent is None or layers["Cage"].parent.name != "Body":
        assert ops.layer.move_to_group(group=str(layers["Body"].id)) == FIN
    layers.active = layers["Cage"]
    ops.mesh.select_all()
    ops.weight.automatic()
    skin = square("Body", "Skin", 0.2, -2.2, 0.4)
    assert ops.object.modifier_add(type="CAGE_DEFORM") == FIN
    at = len(skin.modifiers) - 1
    skin.modifier_set(at, layer="Cage", shape=layers["Cage"].shapes[0][0])
    keys("Body", "Lower", angle=((10, 0.5), (20, 0.0)))
    keys("Body", "Upper", angle=((10, 0.6), (20, -0.6)))


def follow_skin(rig, bone_name):
    constrain(rig, bone_name, "FOLLOW_POINT", follow_deform=("Skin", layers["Skin"].modifiers[-1]["name"]),
              follow_rotation=True)


def follow():
    body()
    arm()
    follow_skin("A", "Arm")
    return "Hand", (1.2, 0)


def shown():
    """Every square as drawn, and how far apart the bones that hang are from the ends they hang from."""
    return {l.name: [tuple(p[:2]) for p in l.shown()[0]] for l in layers.all() if l.type == "VECTOR"}


def off(a, b):
    return max(math.dist(p, q) for name in a for p, q in zip(a[name], b[name]))


def opened():
    assert ops.wm.open_mainfile(filepath=PATH, confirmed="1") == FIN
    # (As in an app just started: nothing simulated yet.)
    assert ops.armature.dynamics_clear_cache() == FIN


def settled_at_once(what):
    doc.frame_current = 0
    assert ops.wm.save_as_mainfile(filepath=PATH) == FIN
    opened()
    last, moves = {}, 0.0
    for f in FRAMES:
        doc.frame_current = f
        first = shown()
        for _ in range(6):
            doc.frame_current = f
            last[f] = shown()
        assert off(first, last[f]) < 2e-3, (what, "first look", f, off(first, last[f]))
        moves = max(moves, off(last[FRAMES[0]], last[f]))
    assert moves > 0.1, (what, "it moves", moves)
    for f in FRAMES:
        opened()
        doc.frame_current = f
        straight = shown()
        assert off(straight, last[f]) < 2e-3, (what, "straight there", f, off(straight, last[f]))
    return last


# --- Hung from a bone each of them moves -----------------------------------------------------------------------------------
for make in (spring, limit, look_at, follow):
    new_file()
    on, at = make()
    hang("In", "A", on, at)
    settled_at_once(make.__name__)

# --- Groups in groups, each hung from a bone of the one around it that is moved so ------------------------------------------
for make in (spring, limit, follow):
    new_file()
    on, at = make()
    hang("B", "A", on, at)
    pupil("B", "Tip", at[0] + 0.6, at[1], "B White")
    hang("C", "B", "Pupil", (at[0] + 0.95, at[1] + 0.3))
    pupil("C", "Tip", at[0] + 1.6, at[1] + 0.3, "C White")
    hang("D", "C", "Pupil", (at[0] + 1.95, at[1] + 0.6))
    settled_at_once(make.__name__ + ", four deep")

# --- With springs of its own ------------------------------------------------------------------------------------------------
for make in (spring, limit, look_at, follow):
    new_file()
    on, at = make()
    hang("In", "A", on, at)
    constrain("In", "Tip", "DYNAMICS")
    square("In", "Tip Square", at[0] + 0.6, at[1], 0.2, "Tip")
    settled_at_once(make.__name__ + ", springs hung from it")

# --- A spring on the bone kept in a shape, in one bone group -----------------------------------------------------------------
new_file()
on, at = limit()
layers.active = layers["A"]
bone("Lash", at, (at[0] + 0.5, at[1]), on)
constrain("A", "Lash", "DYNAMICS")
square("A", "Lash Square", at[0], at[1], 0.2, "Lash")
settled_at_once("a spring on a bone kept in a shape")

# --- A point followed on a drawing that a bone kept in a shape bends ----------------------------------------------------------
new_file()
limit()
square("A", "Cage", 0.9, 0.2, 0.3)
assert layers["Cage"].weight_paint((1.05, 0.35), 1.0, "Pupil") == 4
skin = square("A", "Skin", 0.95, 0.25, 0.2)
assert ops.object.modifier_add(type="CAGE_DEFORM") == FIN
skin.modifier_set(len(skin.modifiers) - 1, layer="Cage", shape=layers["Cage"].shapes[0][0])
group("B")
bone("Root", (1.05, 0.3), (1.55, 0.3))
square("B", "B Square", 1.05, 0.3, 0.2, "Root")
follow_skin("B", "Root")
settled_at_once("a point followed on what a bone kept in a shape bends")

# --- Springs in the outermost and the innermost of three groups, none in the one between -------------------------------------------
def spring_in(rig):
    constrain(rig, "Tip", "DYNAMICS")
    square(rig, rig + " Tip Square", *layers[rig].bones[1]["tail"], 0.2, "Tip")


for flip in (1, -1):
    new_file()
    on, at = spring()
    hang("Between", "A", on, at)
    hang("In", "Between", "Tip", (at[0] + 1, at[1]))
    spring_in("In")
    layers["In"].scale_x = flip
    settled_at_once("springs either side of a group with none, scale %d" % flip)

# --- Springs that start later: back on a frame before, nothing hangs from where they had it ------------------------------------------
new_file()
on, at = spring()
hang("In", "A", on, at)
doc.simulation_start = 8
settled_at_once("springs that start on frame 8")
opened()
doc.frame_current = 5
before = shown()
doc.frame_current = 12
doc.frame_current = 5
assert off(shown(), before) < 2e-3, ("back before the springs start", off(shown(), before))
doc.simulation_start = 1

# --- Springs hung from a spring that swings by its keys, beside one that swings from a bone kept in a shape -----------------------------
for between in (False, True):
    new_file()
    on, at = limit()
    layers.active = layers["A"]
    bone("Lash", at, (at[0] + 0.5, at[1]), on)
    constrain("A", "Lash", "DYNAMICS")
    layers.active = layers["A"]
    bone("Tail", (0.6, 0), (0.6, -0.6), "Arm")
    constrain("A", "Tail", "DYNAMICS")
    if between:
        hang("Between", "A", "Tail", (0.6, -0.6))
    hang("In", "Between" if between else "A", "Tip" if between else "Tail", (1.6 if between else 0.6, -0.6))
    spring_in("In")
    settled_at_once("springs hung beside one on a bone kept in a shape" + (", a group between" if between else ""))

# --- A bone a driver turns that a bone's action turns too, a bone hung or looking anywhere or none ------------------------------------
for how in ("alone", "hung", "looking"):
    new_file()
    arm("Out")
    group("In", "Out")
    bone("Upper", (1, 0), (1.5, 0))
    bone("Lower", (1.5, 0), (2, 0), "Upper")
    bone("Dial", (1, 3), (1.5, 3))
    bone("Knob", (1, 5), (1.5, 5))
    square("In", "In Square", 1.9, -0.05, 0.1, "Lower")
    layers.active = layers["In"]
    if how == "hung":
        assert ops.armature.bone_parent_set(bone="Upper", parent="Hand", parent_layer=str(layers["Out"].id)) == FIN
    elif how == "looking":
        bone("Eye", (5, 0), (5.2, 0))
        bone("Seen", (6, 1), (6.2, 1))
        constrain("In", "Eye", "LOOK_AT", target="Seen")
    ops.armature.select_none()
    layers["In"].select_bone("Dial")
    assert ops.armature.bone_turn_action_new(direction="CCW") == FIN
    doc.frame_current = 20
    layers["In"].bone_set("Upper", angle=1.5)
    assert ops.anim.action_set(name="") == FIN
    keys("In", "Dial", angle=((5, 0.8), (16, 0.8)))
    keys("In", "Knob", angle=((8, 0.8), (16, -0.4)))
    source = [{"name": "k", "layer": layers["In"].id, "path": 'bones["Knob"].angle', "component": -1}]
    assert ops.anim.driver_add(layer=str(layers["In"].id), path='bones["Upper"].angle', expression="k",
                               vars=json.dumps(source)) == FIN
    settled_at_once("driven and in an action, " + how)
    # (And as another bone is dragged.)
    doc.frame_current = 12
    ops.armature.select_none()
    layers["In"].select_bone("Dial")
    drawn = _oanim.debug_move_bones(layers["In"].id, [(0.1, 0.0)] * 2, "Dial", layers["In Square"].id)
    doc.frame_current = 12
    corners = shown()["In Square"]
    middle = [sum(p[i] for p in corners) / len(corners) for i in (0, 1)]
    assert max(math.dist(at, middle) for at in drawn) < 2e-3, ("dragged", how, drawn, middle)

# --- Edited on the frame shown, groups in groups are at once where coming back to the frame has them ---------------------------------
new_file()
on, at = limit()
hang("B", "A", on, at)
pupil("B", "Tip", at[0] + 0.6, at[1], "B White")
hang("C", "B", "Pupil", (at[0] + 0.95, at[1] + 0.3))
pupil("C", "Tip", at[0] + 1.6, at[1] + 0.3, "C White")
hang("D", "C", "Pupil", (at[0] + 1.95, at[1] + 0.6))
doc.frame_current = 12
unturned = shown()
layers.active = layers["A"]
ops.armature.select_none()
layers["A"].select_bone("Arm")
assert ops.armature.rotate(angle="40") == FIN
turned = shown()
doc.frame_current = 5
doc.frame_current = 12
assert off(unturned, turned) > 0.1, "the turn moves them"
assert off(turned, shown()) < 2e-3, ("turned on the frame shown", off(turned, shown()))

# --- Springs worked out frame by frame move a drawing: a group hung from what follows or is kept in it stays at its end ------------------
def apart(outer, bone_name, end, inner):
    """How far the first bone of `inner` is from the end it hangs from."""
    on = next(b for b in layers[outer].bones if b["name"] == bone_name)
    return math.dist(layers[outer].to_document(on[end]), layers[inner].to_document(layers[inner].bones[0]["head"]))


for how in ("following", "kept in"):
    new_file()
    if how == "following":
        rig, turns, outer, on, end = "Body", "Upper", "A", "Hand", "tail"
        at = follow()[1]
        springs = turns
    else:
        rig, turns, outer, on, end = "A", "Arm", "A", "Pupil", "head"
        limit()
        at, springs = (1.0, 0.3), "Hand"
    constrain(rig, springs, "DYNAMICS")
    layers.active = layers[rig]
    bone("Knob", (0, 5), (0.5, 5))
    keys(rig, "Knob", angle=((8, 0.8), (16, -0.4)))
    source = [{"name": "k", "layer": layers[rig].id, "path": 'bones["Knob"].angle', "component": -1}]
    assert ops.anim.driver_add(layer=str(layers[rig].id), path='bones["%s"].angle' % turns, expression="k",
                               vars=json.dumps(source)) == FIN
    hang("In", outer, on, at)
    settled_at_once("springs by frame, hung from a bone %s what they move" % how)
    for f in FRAMES:
        doc.frame_current = f
        for look in range(3):
            assert apart(outer, on, end, "In") < 1e-3, (how, f, look, apart(outer, on, end, "In"))
            doc.frame_current = f

# --- Hung from a chain with a pinned IK End, and from a bone copying another's turn a few frames later: both go by the frame a
# bone layer is posed on -------------------------------------------------------------------------------------------------------
def chain(pinned, hip=False):
    group("A")
    if hip:
        bone("Hip", (0, -0.5), (0, 0))
    bone("Upper", (0, 0), (0.5, 0.15), "Hip" if hip else "")
    bone("Lower", (0.5, 0.15), (1.0, 0), "Upper")
    bone("Foot", (1.0, 0), (1.4, 0.1), "Lower")
    if pinned:
        assert ops.armature.ik_end_add(bone="Lower") == FIN
        assert ops.armature.ik_pin_set(bone="Lower", type="IK_END", to="SCENE") == FIN
    turn = {b["name"]: b["angle"] for b in layers["A"].bones}
    if hip:
        keys("A", "Hip", angle=((6, turn["Hip"] + 0.7),))
        keys("A", "Upper", angle=((6, turn["Upper"] + 0.8), (18, turn["Upper"] + 0.7)))
        return
    keys("A", "Upper", angle=((6, turn["Upper"] + 0.7), (12, turn["Upper"] - 0.5), (24, turn["Upper"] + 0.3)))
    keys("A", "Lower", angle=((6, turn["Lower"] + 0.3), (12, turn["Lower"] - 0.4), (24, turn["Lower"] + 0.5)))


for on, at in (("Foot", (1.4, 0.1)), ("Lower", (1.0, 0))):
    new_file()
    chain(True)
    hang("In", "A", on, at)
    settled_at_once("hung from a pinned chain, " + on)
new_file()
arm()
bone("Late", (0, 1), (0.6, 1))
keys("A", "Arm", angle=SWING)
constrain("A", "Late", "COPY_ROTATION", target="Arm", delay=3)
hang("In", "A", "Late", (0.6, 1))
settled_at_once("hung from a bone with a Delay")

# --- Springs along a chain with a pinned IK End, an action bone's action moving it: a frame is the same however it is reached --------
# (Three bones long: the pin alone says how two lie, whatever turns them.)
new_file()
chain(True, hip=True)
layers.active = layers["A"]
bone("Turner", (0, 1), (0.4, 1))
bone("Side", (0.3, 0.4), (0.7, 0.5), "Hip")
square("A", "Side Square", 0.6, 0.4, 0.2, "Side")
constrain("A", "Side", "DYNAMICS")
layers.active = layers["A"]
ops.armature.select_none()
layers["A"].select_bone("Turner")
assert ops.armature.bone_turn_action_new(direction="CCW") == FIN and doc.action
doc.frame_current = 10
layers["A"].bone_set("Upper", angle=next(b["angle"] for b in layers["A"].bones if b["name"] == "Upper") + 0.6)
assert ops.anim.action_set(name="") == FIN and not doc.action
keys("A", "Turner", angle=((6, -0.2), (12, 1.3), (18, 1.0)))
assert ops.wm.save_as_mainfile(filepath=PATH) == FIN
for f in (4, 8, 11, 12, 14):
    opened()
    for g in range(1, f + 1):
        doc.frame_current = g
    played = shown()
    for before in ((), (16,), (22, 3)):
        opened()
        for g in before + (f,):
            doc.frame_current = g
        assert off(shown(), played) < 2e-3, ("springs under a pinned chain an action moves", f, before, off(shown(), played))

print("hung bones first look ok")
