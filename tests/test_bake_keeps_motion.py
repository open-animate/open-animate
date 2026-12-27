"""Bake Dynamics keeps what plays: the frames before the springs start stay as they were, whether the bone was keyed there or
not, and it says which other timelines the springs stop in, as the Dynamics constraints go off in all of them at once,
and which bones a driver sets whatever their keys say.

Run with:  OpenAnimate --background --python tests/test_bake_keeps_motion.py
"""

import json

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


def hair():
    """Both ends of the hair on every frame."""
    shown = {}
    for f in range(0, END + 1):
        doc.frame_current = f
        b = next(b for b in layers["Tuft"].bones if b["name"] == "Hair")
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

# --- A driver on what is baked: it sets the bone whatever its keys say, and that is said --------------------------------------------
def driven(path, **more):
    """The rig with a driver on `path` that reads the knob."""
    rig()
    keys("Knob", angle=((8, 0.8), (16, -0.4)))
    layers["Tuft"].bone_constraint_set("Hair", 0, position_spring={"enabled": True})
    source = [{"name": "k", "layer": layers["Tuft"].id, "path": 'bones["Knob"].angle', "component": -1}]
    assert ops.anim.driver_add(layer=str(layers["Tuft"].id), path=path, expression="k", vars=json.dumps(source),
                               **more) == FIN
    return hair(), bake(), hair()


for path, more in (('bones["Hair"].angle', {}), ('bones["Hair"].position', {"component": "1"})):
    live, said, baked = driven(path, **more)
    assert off(live, baked) > 0.01, path
    assert "Hair loses its swing, set by a driver" in said, (path, said)
    assert "differently" not in said, (path, said)

# (One on what the bake doesn't key takes nothing away.)
live, said, baked = driven('bones["Arm"].angle')
assert off(live, baked) < 2e-3 and "driver" not in said, (said, off(live, baked))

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

print("bake keeps ok")
