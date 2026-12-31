"""Springs on bones that more than keys move: a bone a driver turns, or one following a point of a bent drawing. They
swing from where each earlier frame has the bone, so a frame shows the same gone to straight after the file is opened,
played up to or scrubbed back to, a driven bone's springs swing as they do from the same turn keyed, and baking keeps
what shows.

Run with:  OpenAnimate --background --python tests/test_springs_by_frame.py
"""

import json
import math
import os
import tempfile

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
PATH = os.path.join(tempfile.mkdtemp(), "springs.oanim")
FRAMES = (4, 9, 14, 22, 40)


def rig(name):
    ops.layer.select_none()
    assert ops.layer.new_bone() == {'FINISHED'}
    made = layers.active
    made.name = name
    if made.parent is not None:
        assert ops.layer.move_to_group(group="0") == {'FINISHED'}
    layers.active = layers[name]


def bone(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]),
                                 tail_y=str(tail[1]), parent=parent) == {'FINISHED'}
    ops.armature.select_none()


def drawing(inside, name, points):
    layers.active = layers[inside]
    assert ops.layer.new() == {'FINISHED'}
    made = layers.active
    made.name = name
    made.add_curve(points, closed=True, fill=True)
    if made.parent is None or made.parent.name != inside:
        assert ops.layer.move_to_group(group=str(layers[inside].id)) == {'FINISHED'}
    layers.active = layers[name]
    return layers[name]


def constraint(name, bone_name, kind):
    layers.active = layers[name]
    assert ops.armature.constraint_add(type=kind, bone=bone_name) == {'FINISHED'}


def driver(layer, path, expression, **more):
    source = [{"name": "k", "layer": layers["Body"].id, "path": 'bones["Knob"].angle', "component": -1}]
    assert ops.anim.driver_add(layer=str(layers[layer].id), path=path, expression=expression, vars=json.dumps(source),
                               **more) == {'FINISHED'}


def scene(follow, body_springs=False):
    """A body whose drawing bends, and a tuft (an arm with a springing bone on it) that can follow a point of it."""
    assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
    doc.frame_current = 0
    doc.auto_key = True
    rig("Tuft")
    bone("Arm", (0.6, 0), (1.2, 0))
    bone("Hair", (1.2, 0), (1.8, 0), "Arm")
    rig("Body")
    bone("Lower", (-1, 0), (0, 0))
    bone("Upper", (0, 0), (1, 0), "Lower")
    bone("Knob", (-1, -2), (-0.5, -2))
    drawing("Body", "Cage", [(-1, -0.3), (1, -0.3), (1, 0.3), (-1, 0.3)])
    ops.mesh.select_all()
    ops.weight.automatic()
    skin = drawing("Body", "Skin", [(-0.9, -0.2), (0.9, -0.2), (0.9, 0.2), (-0.9, 0.2)])
    assert ops.object.modifier_add(type="CAGE_DEFORM") == {'FINISHED'}
    at = len(skin.modifiers) - 1
    skin.modifier_set(at, layer="Cage", shape=layers["Cage"].shapes[0][0])
    if follow:
        constraint("Tuft", "Arm", "FOLLOW_POINT")
        layers["Tuft"].bone_constraint_set("Arm", 0, follow_deform=("Skin", skin.modifiers[at]["name"]),
                                           follow_rotation=True)
    constraint("Tuft", "Hair", "DYNAMICS")
    if body_springs:
        constraint("Body", "Upper", "DYNAMICS")
    for frame, lower, upper, knob in ((10, 0.5, 0.6, 1.0), (20, 0.0, -0.6, 0.0)):
        doc.frame_current = frame
        for name, angle in (("Lower", lower), ("Upper", upper), ("Knob", knob)):
            layers["Body"].bone_set(name, angle=angle)
    doc.frame_current = 0


def hair(frame):
    doc.frame_current = frame
    return next(b for b in layers["Tuft"].bones if b["name"] == "Hair")["tail"]


def opened():
    assert ops.wm.open_mainfile(filepath=PATH, confirmed="1") == {'FINISHED'}
    # (As in an app just started: nothing simulated yet.)
    assert ops.armature.dynamics_clear_cache() == {'FINISHED'}


def shows_the_same(what):
    """Each frame alike gone to straight, played up to and scrubbed back to; the hair on each."""
    assert ops.wm.save_as_mainfile(filepath=PATH) == {'FINISHED'}
    opened()
    played = {f: hair(f) for f in range(0, 41)}
    back = {f: hair(f) for f in reversed(FRAMES)}
    for f in FRAMES:
        opened()
        straight = hair(f)
        assert math.dist(played[f], straight) < 1e-4, (what, f, "straight", played[f], straight)
        assert math.dist(played[f], back[f]) < 1e-4, (what, f, "back", played[f], back[f])
    return played


# --- Hung from a bone with Follow Point ------------------------------------------------------------------------------------
scene(follow=True)
shows_the_same("follow point")
# (Where nothing moves any more it hangs still, however long the way there was.)
assert math.dist(hair(100), hair(101)) < 1e-4

# --- What it follows springs too --------------------------------------------------------------------------------------------
scene(follow=True, body_springs=True)
shows_the_same("following springs")

# --- Drivers on what moves it --------------------------------------------------------------------------------------------------
for layer, path, expression, more in (
        ("Tuft", 'bones["Arm"].constraints[0].influence', "frame / 20", {}),
        ("Tuft", "rotation", "k * 30", {}),
        ("Tuft", 'bones["Arm"].angle', "k * 0.5", {}),
        ("Tuft", 'bones["Hair"].constraints[0].influence', "1 - k", {}),
        ("Body", 'bones["Lower"].angle', "k * 0.4", {}),
        ("Skin", "position", "k * 0.5", {"component": "0"})):
    scene(follow=True)
    driver(layer, path, expression, **more)
    shows_the_same(path)

# --- Hung from a driven bone, it swings as from the same turn keyed -------------------------------------------------------------
scene(follow=False)
for frame, angle in ((10, 1.0), (20, 0.0)):
    doc.frame_current = frame
    layers["Tuft"].bone_set("Arm", angle=angle)
doc.frame_current = 0
keyed = {f: hair(f) for f in range(0, 41)}
scene(follow=False)
driver("Tuft", 'bones["Arm"].angle', "k")
driven = shows_the_same("a driven bone")
apart = {f: round(math.dist(keyed[f], driven[f]), 3) for f in keyed}
assert max(apart.values()) < 2e-3, ("as keyed", apart)
layers["Tuft"].bone_constraint_set("Hair", 0, enabled=False)
assert max(math.dist(driven[f], hair(f)) for f in driven) > 0.05, "and it does swing"

# --- A bone group with no springs, hung from the swinging bone, stays at its end ------------------------------------------------
def hung(name, outer, bone_name, at):
    """A bone group inside `outer`, its one bone hung from `outer`'s bone `bone_name`, whose end is `at`."""
    doc.frame_current = 0
    layers.active = layers[outer]
    assert ops.layer.new_bone() == {'FINISHED'}
    layers.active.name = name
    if layers[name].parent is None or layers[name].parent.name != outer:
        layers.active = layers[name]
        assert ops.layer.move_to_group(group=str(layers[outer].id)) == {'FINISHED'}
    layers.active = layers[name]
    bone(name + " Bone", at, (at[0] + 0.4, at[1]))
    assert ops.armature.bone_parent_set(bone=name + " Bone", parent=bone_name,
                                        parent_layer=str(layers[outer].id)) == {'FINISHED'}


def end_apart(outer, outer_bone, inner):
    """How far the head of `inner`'s bone is from the tail of the one it hangs from."""
    a = next(b for b in layers[outer].bones if b["name"] == outer_bone)["tail"]
    b = next(iter(layers[inner].bones))["head"]
    return math.dist(layers[outer].to_document(a), layers[inner].to_document(b))


for what, path in (("driven", 'bones["Arm"].angle'), ("a driver on another bone", 'bones["Aside"].angle')):
    scene(follow=False)
    layers.active = layers["Tuft"]
    bone("Aside", (0, 3), (0.5, 3))
    for frame, angle in ((10, 1.0), (20, 0.0)):
        doc.frame_current = frame
        layers["Tuft"].bone_set("Arm", angle=angle)
    doc.frame_current = 0
    driver("Tuft", path, "k")
    hung("Beads", "Tuft", "Hair", (1.8, 0))
    hung("Charm", "Beads", "Beads Bone", (2.2, 0))
    for f in range(1, 31):
        for look in range(3):
            doc.frame_current = f
            apart = end_apart("Tuft", "Hair", "Beads"), end_apart("Beads", "Beads Bone", "Charm")
            assert max(apart) < 1e-4, (what, f, look, apart)

# --- Baked, it goes on as it showed ---------------------------------------------------------------------------------------------
opened()
doc.frame_end = 40
layers.active = layers["Tuft"]
doc.frame_current = 0
assert ops.armature.dynamics_bake() == {'FINISHED'}
assert max(math.dist(driven[f], hair(f)) for f in range(1, 41)) < 2e-3, "baked"

# A driver that reads the frame itself, on what else turns the springing bone: baked as that is on each frame, not on the one shown.
scene(follow=False)
doc.frame_end = 40
constraint("Tuft", "Hair", "COPY_ROTATION")
layers["Tuft"].bone_constraint_set("Hair", 1, target="Arm")
for frame, angle in ((10, 1.0), (20, 0.0), (30, 0.8)):
    doc.frame_current = frame
    layers["Tuft"].bone_set("Arm", angle=angle)
driver("Tuft", 'bones["Hair"].constraints[1].influence', "frame / 40")
for shown in (0, 25):
    doc.frame_current = 0
    was = {f: hair(f) for f in range(1, 41)}
    layers.active = layers["Tuft"]
    doc.frame_current = shown
    assert ops.armature.dynamics_bake() == {'FINISHED'}
    apart = {f: round(math.dist(was[f], hair(f)), 4) for f in was}
    assert max(apart.values()) < 5e-3, ("baked on frame %d" % shown, max(apart.values()), apart)
    assert ops.ed.undo() == {'FINISHED'}

print("springs by frame ok")
