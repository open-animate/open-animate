"""Bake Dynamics keeps what plays: the frames before the springs start stay as they were, whether the bone was keyed there or
not, and it says which other timelines the springs stop in, as the Dynamics constraints go off in all of them at once,
and that a bone a driver sets whatever its keys say keeps its springs.

Run with:  OpenAnimate --background --python tests/test_bake_keeps_motion.py
"""

import json
import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
FIN = {'FINISHED'}
END = 28


def rig():
    """An arm that turns, a springing hair hung from it, and a knob beside."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.frame_end = END
    doc.auto_key = True
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Tuft"
    for name, x, y, parent in (("Arm", 0, 0, ""), ("Hair", 0.6, 0, "Arm"), ("Knob", 0, -2, "")):
        assert ops.armature.bone_add(name=name, head_x=str(x), head_y=str(y), tail_x=str(x + 0.6), tail_y=str(y),
                                     parent=parent) == FIN
        ops.armature.select_none()
    assert ops.armature.constraint_add(type="DYNAMICS", bone="Hair") == FIN
    keys("Arm", angle=((8, 1.0), (16, -0.4)))


def keys(bone, **channels):
    for channel, values in channels.items():
        for frame, value in values:
            doc.frame_current = frame
            layers["Tuft"].bone_set(bone, **{channel: value})
    doc.frame_current = 0


def hair(name="Hair"):
    """Both ends of the hair (or bone `name`) on every frame."""
    shown = {}
    for f in range(0, END + 1):
        doc.frame_current = f
        b = next(b for b in layers["Tuft"].bones if b["name"] == name)
        shown[f] = tuple(b["head"]) + tuple(b["tail"])
    doc.frame_current = 0
    return shown


def off(a, b):
    return max(max(abs(p - q) for p, q in zip(a[f], b[f])) for f in a)


def bake():
    """What Bake Dynamics says."""
    doc.frame_current = 0
    layers.active = layers["Tuft"]
    assert ops.armature.dynamics_bake() == FIN
    return str(oanim.wm.banner_report())


# --- The springs start later than frame 1: the frames before play as they did ------------------------------------------------
for what, hair_keys in (("not keyed", {}),
                        ("keyed before the start", {"angle": ((3, 0.5),)}),
                        ("keyed across the start", {"angle": ((3, 0.5), (13, -0.8))}),
                        ("moved across the start", {"position": ((4, (0.8, 0.3)), (12, (0.5, -0.4)))})):
    for start in (1, 2, 8):
        rig()
        keys("Hair", **hair_keys)
        layers["Tuft"].bone_constraint_set("Hair", 0, position_spring={"enabled": True})
        doc.simulation_start = start
        doc.gravity = 20.0
        live = hair()
        bake()
        baked = hair()
        assert off(live, baked) < 2e-3, (what, start, {f: (live[f], baked[f]) for f in live if off({f: live[f]}, baked) > 2e-3})

# --- An action bone that sizes the bone the springs stretch: its size goes on being added, so the keys leave it out ---------------------
rig()
layers["Tuft"].bone_constraint_set("Hair", 0, scale_spring={"enabled": True, "stretch": 1.0})
layers.active = layers["Tuft"]
layers["Tuft"].select_bone("Knob")
assert ops.anim.action_new(name="Knob", action_bone="1") == FIN
doc.frame_current = 10
layers["Tuft"].bone_set("Knob", angle=1.0)
layers["Tuft"].bone_set("Hair", scale=(1.4, 1.5))
doc.frame_current = 0
assert ops.anim.action_set(name="") == FIN
keys("Knob", angle=((20, 1.0),))
live = hair()
assert math.dist(live[20][:2], live[20][2:]) > 0.7, "the knob makes it longer"
bake()
assert off(live, hair()) < 2e-3, off(live, hair())

# --- Baked in one timeline: the others whose springs stop are named --------------------------------------------------------------
def timeline(name):
    doc.frame_current = 0
    layers.active = layers["Tuft"]
    ops.anim.action_set(name=name, layer=str(layers["Tuft"].id))
    assert doc.action == name, (doc.action, name)


def with_actions():
    """The rig with an action that turns the arm, an empty one, one that only turns the knob and one the knob plays."""
    rig()
    layers.active = layers["Tuft"]
    for name in ("Wave", "Empty"):
        assert ops.anim.action_new(name=name, layer=str(layers["Tuft"].id)) == FIN
        if name == "Wave":
            keys("Arm", angle=((6, -1.0), (14, 0.8)))
        timeline("")
    ops.armature.select_none()
    layers["Tuft"].select_bone("Knob")
    assert ops.armature.bone_turn_action_new(direction="CCW") == FIN
    keys("Arm", angle=((10, 0.5),))
    timeline("")


for here, says in (("", ('"Wave"',)), ("Wave", ("the mainline",)), ("Empty", ("the mainline", '"Wave"'))):
    with_actions()
    timeline(here)
    if here == "Empty":
        # (Hanging from nothing keyed there: gravity gives it something to bake, and to lose in each of the others.)
        doc.gravity = 5.0
    else:
        live = hair()
    said = bake()
    assert "the springs stop in " + ", ".join(says) + " too" in said, (here, said)
    assert "Knob" not in said and "Empty" not in said, (here, said)
    if here != "Empty":
        assert off(live, hair()) < 2e-3, here

# With no other timeline to lose anything, nothing is said of it.
rig()
said = bake()
assert "Baked" in said and "stop" not in said, said

# --- A driver on what is baked: it sets the bone whatever its keys say, so it keeps its springs, and that is said ------------------
def driven(path, **more):
    """The rig with a springing tip on the hair, a springing tassel beside, and a driver on `path` that reads the knob: every bone
    as shown before and after the bake, and what it said."""
    rig()
    keys("Knob", angle=((8, 0.8), (16, -0.4)))
    for name, x, y, parent in (("Tip", 1.2, 0, "Hair"), ("Tassel", 0.6, 0.5, "Arm")):
        assert ops.armature.bone_add(name=name, head_x=str(x), head_y=str(y), tail_x=str(x + 0.4), tail_y=str(y), parent=parent) == FIN
        ops.armature.select_none()
        if spring_all:
            assert ops.armature.constraint_add(type="DYNAMICS", bone=name) == FIN
    layers["Tuft"].bone_constraint_set("Hair", 0, position_spring={"enabled": True})
    source = [{"name": "k", "layer": layers["Tuft"].id, "path": 'bones["Knob"].angle', "component": -1}]
    assert ops.anim.driver_add(layer=str(layers["Tuft"].id), path=path, expression="k", vars=json.dumps(source),
                               **more) == FIN
    names = ("Arm", "Hair", "Tip", "Tassel")
    live = {n: hair(n) for n in names}
    layers.active = layers["Tuft"]
    assert ops.armature.dynamics_bake() == (FIN if spring_all else {"CANCELLED"})
    said = str(oanim.wm.banner_report())
    baked = {n: hair(n) for n in names}
    return max(off(live[n], baked[n]) for n in names), said


def springs(name):
    return any(c["enabled"] for c in layers["Tuft"].bone_constraints(name) if c["type"] == "DYNAMICS")


spring_all = True
for path, more in (('bones["Hair"].angle', {}), ('bones["Hair"].position', {"component": "1"}), ('bones["Tip"].angle', {})):
    apart, said = driven(path, **more)
    assert apart < 2e-3, (path, "plays as it did", apart)
    one, other = ("Tip", "Hair") if "Tip" in path else ("Hair", "Tip")
    assert one + " keeps its springs, set by a driver, and so does the rest of the strand (" + other + ")" in said, (path, said)
    assert "differently" not in said, (path, said)
    assert springs("Hair") and springs("Tip") and not springs("Tassel"), (path, "only the tassel is baked")
    assert not layers["Tuft"].keyframes('bones["Tip"].angle') and layers["Tuft"].keyframes('bones["Tassel"].angle'), path

# With no other bone to bake, nothing is, and it says why.
spring_all = False
apart, said = driven('bones["Hair"].angle')
assert apart == 0 and "Nothing baked: Hair keeps its springs, set by a driver" in said, (apart, said)
assert springs("Hair") and not layers["Tuft"].keyframes('bones["Hair"].angle'), "as it was"

# Beside a pinned leg with a spring in it, and a tassel that hangs from neither: IK turns the hip that the hair hangs from for the leg,
# and what the hair's springs go by would change with the leg baked. So the leg keeps its springs too, and only the tassel is baked.
def beside_leg(leg_on_hip):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current, doc.frame_end, doc.auto_key = 0, END, True
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Tuft"
    hip = "Hip" if leg_on_hip else "Stand"
    for name, head, tail, parent in (("Hip", (0, -1), (0, -.5), ""), ("Stand", (0, -1), (0, -.8), ""), ("Arm", (0, -.5), (.4, 0), "Hip"),
                                     ("Hair", (.4, 0), (.8, 0), "Arm"), ("Tip", (.8, 0), (1.2, 0), "Hair"),
                                     ("Leg", (0, -1), (.3, -1.5), hip), ("Shin", (.3, -1.5), (0, -2), "Leg"),
                                     ("Post", (-1, 0), (-1, .4), ""), ("Tassel", (-1, .4), (-.6, .4), "Post"), ("Knob", (-2, -2), (-1.5, -2), "")):
        assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                     parent=parent) == FIN
        ops.armature.select_none()
    for name in ("Hair", "Tip", "Leg", "Tassel"):
        assert ops.armature.constraint_add(type="DYNAMICS", bone=name) == FIN
    assert ops.armature.ik_end_add(bone="Shin") == FIN
    assert ops.armature.ik_pin_set(bone="Shin", type="IK_END", to="SCENE") == FIN
    rest = {b["name"]: b["setup_angle"] for b in layers["Tuft"].bones}
    for frame, turn in ((4, .4), (9, -.3), (15, .35)):
        keys("Hip", angle=((frame, rest["Hip"] + turn),))
        keys("Stand", angle=((frame, rest["Stand"] + turn),))
        keys("Arm", angle=((frame, rest["Arm"] - 2 * turn),))
        keys("Post", angle=((frame, rest["Post"] + turn),))
        keys("Knob", angle=((frame, rest["Knob"] + turn),))
    source = [{"name": "k", "layer": layers["Tuft"].id, "path": 'bones["Knob"].angle', "component": -1}]
    assert ops.anim.driver_add(layer=str(layers["Tuft"].id), path='bones["Hair"].angle', expression="k*.5", vars=json.dumps(source)) == FIN
    live = {n: hair(n) for n in rest}
    said = bake()
    return max(off(live[n], hair(n)) for n in rest), said


apart, said = beside_leg(True)
assert apart < 5e-3, ("beside a pinned leg", apart, said)
assert "Leg keeps its springs too, in the pinned chain Hair hangs from" in said and "differently" not in said, said
assert springs("Leg") and springs("Hair") and not springs("Tassel")
# (A leg that hangs elsewhere is baked.)
apart, said = beside_leg(False)
assert apart < 5e-3 and "Leg keeps" not in said and "differently" not in said, (apart, said)
assert not springs("Leg") and springs("Hair") and not springs("Tassel")

# A driver on a bone without springs in the pinned leg's own chain: IK turned it from where the driver has it, which no key can, so the
# leg keeps its springs. Only the tassel is baked. One hung from the driven bone still follows it.
def chain_driven(target, spring):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current, doc.frame_end, doc.auto_key = 0, END, True
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Tuft"
    for name, head, tail, parent in (("Hip", (0, -1), (0, -.5), ""), ("Arm", (0, -.5), (.4, 0), "Hip"), ("Leg", (0, -1), (.3, -1.5), "Hip"),
                                     ("Shin", (.3, -1.5), (0, -2), "Leg"), ("Toe", (0, -2), (.3, -2), "Shin"),
                                     ("Post", (-1, 0), (-1, .4), ""), ("Tassel", (-1, .4), (-.6, .4), "Post"), ("Knob", (-2, -2), (-1.5, -2), "")):
        assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                     parent=parent) == FIN
        ops.armature.select_none()
    for name in (spring, "Tassel"):
        assert ops.armature.constraint_add(type="DYNAMICS", bone=name) == FIN
    assert ops.armature.ik_end_add(bone="Shin") == FIN
    assert ops.armature.ik_pin_set(bone="Shin", type="IK_END", to="SCENE") == FIN
    rest = {b["name"]: b["setup_angle"] for b in layers["Tuft"].bones}
    for frame, turn in ((4, .6), (9, -.5), (15, .7)):
        keys("Knob", angle=((frame, rest["Knob"] + turn),))
        keys("Post", angle=((frame, rest["Post"] + turn),))
    source = [{"name": "k", "layer": layers["Tuft"].id, "path": 'bones["Knob"].angle', "component": -1}]
    assert ops.anim.driver_add(layer=str(layers["Tuft"].id), path='bones["%s"].angle' % target, expression="k*.5", vars=json.dumps(source)) == FIN
    live = {n: hair(n) for n in rest}
    said = bake()
    return max(off(live[n], hair(n)) for n in rest), said


for target, spring in (("Hip", "Leg"), ("Hip", "Shin"), ("Leg", "Shin")):
    apart, said = chain_driven(target, spring)
    assert apart < 5e-3, ("driven in the pinned chain", target, spring, apart, said)
    assert "%s keeps its springs, as a driver sets %s in the same pinned chain" % (spring, target) in said, (target, spring, said)
    assert springs(spring) and not springs("Tassel"), (target, spring)
# (A toe that hangs from the leg shows as its driver has it: the leg is baked.)
apart, said = chain_driven("Toe", "Leg")
assert apart < 5e-3 and "keeps its springs" not in said and not springs("Leg"), (apart, said)

# (One on what the bake doesn't key takes nothing away.)
spring_all = True
apart, said = driven('bones["Arm"].angle')
assert apart < 2e-3 and "driver" not in said and not springs("Hair"), (said, apart)

# --- A springing foot hung from a leg whose pinned end turns it back as the leg reaches (Keep Angle) -----------------------------------
def foot(end, keep):
    """A leg that stays where it stands as the hip moves, the IK End on its `end`: the shin's tail, or a toe's head."""
    rig()
    layers.active = layers["Tuft"]
    for name, head, tail, parent in (("Hip", (0, 5.5), (0, 5), ""), ("Thigh", (0, 5), (0.1, 4), "Hip"),
                                     ("Shin", (0.1, 4), (0, 3), "Thigh"), ("Foot", (0, 3), (0.5, 3), "Shin"),
                                     ("Toe", (0, 3), (0.2, 2.8), "Shin")):
        assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]),
                                     tail_y=str(tail[1]), parent=parent) == FIN
        ops.armature.select_none()
    assert ops.armature.constraint_add(type="DYNAMICS", bone="Foot") == FIN
    # (On a bone this much shorter than the one it hangs from it goes at its head.)
    on = "Shin" if end == "tail" else "Toe"
    assert ops.armature.ik_end_add(bone=on) == FIN
    assert ops.armature.ik_pin_set(bone=on, type="IK_END", to="SCENE") == FIN
    at = next(i for i, c in enumerate(layers["Tuft"].bone_constraints(on)) if c["type"] == "IK_END")
    layers["Tuft"].bone_constraint_set(on, at, keep_angle=keep)
    keys("Hip", position=((8, (0.5, 0.3)), (16, (-0.4, -0.2))), angle=((8, 0.4), (16, -0.5)))

    def shown():
        out = {}
        for f in range(0, END + 1):
            doc.frame_current = f
            b = next(b for b in layers["Tuft"].bones if b["name"] == "Foot")
            out[f] = (b["tail"][0] - b["head"][0], b["tail"][1] - b["head"][1])
        doc.frame_current = 0
        return out

    live = shown()
    return live, bake(), shown()


for end in ("tail", "head"):
    for keep in (True, False):
        live, said, baked = foot(end, keep)
        assert off(live, baked) < 2e-3, (end, keep, off(live, baked), said)
        assert "Baked" in said and "differently" not in said, (end, keep, said)


# --- A spring on a bone inside a pinned chain: baked, it keys the chain on every frame, so IK turns the others no more. They are
# keyed as IK had them, and named. In one bone layer or two, the springs starting later, and one bone layer's alone baked
def pinned(inner, keep, spring, start=1, pin=True, keyed=None):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.simulation_start = start
    doc.frame_current = 0
    doc.frame_end = END
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Trunk"
    add("Trunk", "Base", (0, -.6), (0, 0))
    limb = "Trunk"
    if inner:
        layers.active = layers["Trunk"]
        assert ops.layer.new_bone() == FIN
        layers.active.name = limb = "Limb"
        if layers[limb].parent is None:
            assert ops.layer.move_to_group(group=str(layers["Trunk"].id)) == FIN
    add(limb, "One", (0, 0), (.8, .3), "" if inner else "Base")
    if inner:
        assert ops.armature.bone_parent_set(bone="One", parent="Base", parent_layer=str(layers["Trunk"].id)) == FIN
    add(limb, "Two", (.8, .3), (1.5, -.1), "One")
    add(limb, "Three", (1.5, -.1), (1.9, -.1), "Two")
    if not inner:
        assert ops.armature.ik_base_add(bone="Base") == FIN
    assert ops.armature.ik_end_add(bone="Three") == FIN
    at = next(i for i, c in enumerate(layers[limb].bone_constraints("Three")) if c["type"] == "IK_END")
    layers[limb].bone_constraint_set("Three", at, ik_head=True, keep_angle=keep)
    if pin:
        assert ops.armature.ik_pin_set(bone="Three", type="IK_END", to="SCENE") == FIN
    for frame, turn in ((5, .15), (16, -.12)):
        doc.frame_current = frame
        b = next(b for b in layers["Trunk"].bones if b["name"] == "Base")
        layers["Trunk"].bone_set("Base", angle=b["setup_angle"] + turn)
    if keyed:
        doc.frame_current = keyed
        b = next(b for b in layers[limb].bones if b["name"] == "One")
        layers[limb].bone_set("One", angle=b["angle"] + .2)
    doc.frame_current = 0
    layers.active = layers["Trunk" if spring == "Base" else limb]
    ops.armature.select_none()
    assert ops.armature.constraint_add(type="DYNAMICS", bone=spring) == FIN
    return limb


def add(layer, name, head, tail, parent=""):
    layers.active = layers[layer]
    ops.armature.select_none()
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent=parent) == FIN


def limb_shown(limb):
    shown = {}
    for f in range(0, END + 1):
        doc.frame_current = f
        shown[f] = [v for b in layers[limb].bones if b["name"] in ("One", "Two", "Three") for e in ("head", "tail")
                    for v in layers[limb].to_document(b[e][:2])]
    doc.frame_current = 0
    return shown


for inner in (False, True):
    for keep in (True, False):
        for spring in ("One", "Two"):
            for start in (1, 8):
                for one in (False, True):
                    what = (inner, keep, spring, start, one)
                    limb = pinned(inner, keep, spring, start)
                    live = limb_shown(limb)
                    layers.active = layers[limb]
                    assert ops.armature.dynamics_bake(all="0" if one else "1") == FIN
                    said = str(oanim.wm.banner_report())
                    assert off(live, limb_shown(limb)) < 3e-3, (what, off(live, limb_shown(limb)), said)
                    assert ("Two" if spring == "One" else "One") in said and "as IK turned them" in said, (what, said)
                    assert ops.ed.undo() == FIN
                    assert off(live, limb_shown(limb)) < 1e-4, what

# (With no pin only the bone with the spring is keyed.)
limb = pinned(False, True, "Two", pin=False)
layers.active = layers[limb]
assert ops.armature.dynamics_bake() == FIN
assert "IK" not in str(oanim.wm.banner_report()), oanim.wm.banner_report()

# --- A spring on what a pinned chain hangs from: baked, its swing is on the frames the chain is keyed on too, and so where its path
# goes from there. That chain is keyed and named as well; one with no keys of its own keeps its path and gets none
for inner in (False, True):
    for keep in (True, False):
        for start in (1, 8):
            for one in (False, True):
                for keyed in (10, None):
                    what = (inner, keep, start, one, keyed)
                    limb = pinned(inner, keep, "Base", start, keyed=keyed)
                    live = limb_shown(limb)
                    layers.active = layers["Trunk"]
                    assert ops.armature.dynamics_bake(all="0" if one else "1") == FIN
                    said = str(oanim.wm.banner_report())
                    assert off(live, limb_shown(limb)) < 3e-3, (what, off(live, limb_shown(limb)), said)
                    assert ("as IK turned them" in said) == bool(keyed), (what, said)
                    assert ops.ed.undo() == FIN
                    assert off(live, limb_shown(limb)) < 1e-4, what

print("bake keeps ok")
