"""Copy Location, Copy Rotation and Copy Scale (2026-12-08): the target's value read in Target Space
(World, Local With Parent, Local), put in Owner Space in place of the bone's own or added to it (Offset, Mix Add),
with Head/Tail, Axis, Invert, Power, Make Uniform, Additive, Factor and Delay; the old names and old files open
doing what they did.

Run with:  OpenAnimate --background --python tests/test_copy_constraints.py
"""

import json
import math
import pathlib
import tempfile
import zipfile

import oanim

doc = oanim.data.document
layers = oanim.data.layers
ops = oanim.ops


def close(a, b, eps=1e-4):
    if isinstance(a, (int, float)):
        return abs(a - b) < eps
    return math.dist(a, b) < eps


def wrap(a):
    return (a + math.pi) % (2 * math.pi) - math.pi


def scene():
    """Lead under Base_L, Follower under Base_R, the two parents turned different ways."""
    global rig
    assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
    doc.frame_current = 0
    assert ops.layer.new_bone() == {'FINISHED'}
    rig = layers.active
    ops.armature.bone_add(name="Base_L", head_x="-3", head_y="-1", tail_x="-2.2", tail_y="-0.4", parent="")
    ops.armature.bone_add(name="Lead", head_x="-1.5", head_y="0", tail_x="-0.5", tail_y="0.5", parent="Base_L")
    ops.armature.bone_add(name="Base_R", head_x="3", head_y="-1", tail_x="2.4", tail_y="-0.2", parent="")
    ops.armature.bone_add(name="Follower", head_x="1.5", head_y="0.5", tail_x="2.4", tail_y="0.2", parent="Base_R")


def bone(name):
    return next(b for b in rig.bones if b["name"] == name)


def on_screen(name):
    b = bone(name)
    return math.atan2(b["tail"][1] - b["head"][1], b["tail"][0] - b["head"][0])


def along(name):
    b = bone(name)
    return math.dist(b["head"], b["tail"]) / b["length"]


def add(kind, **values):
    rig.select_bone("Follower")
    assert ops.armature.constraint_add(type=kind, bone="Follower") == {'FINISHED'}
    index = len(rig.bone_constraints("Follower")) - 1
    rig.bone_constraint_set("Follower", index, target="Lead", **values)
    return index


def pose(frame=10, lead_angle=0.6, lead_pos=(0.3, 0.2), lead_scale=(1.0, 1.0), base_r=-0.4, own_angle=None):
    """Lead, Base_R (and Follower's own angle) posed on `frame`, read on it fresh."""
    doc.frame_current = frame
    lead = bone("Lead")
    rig.bone_set("Lead", angle=lead["setup_angle"] + lead_angle,
                 position=(lead["setup_position"][0] + lead_pos[0], lead["setup_position"][1] + lead_pos[1]),
                 scale=lead_scale)
    rig.bone_set("Base_R", angle=bone("Base_R")["setup_angle"] + base_r)
    if own_angle is not None:
        rig.bone_set("Follower", angle=bone("Follower")["setup_angle"] + own_angle)
    doc.frame_current = frame + 1
    doc.frame_current = frame


# --- Names: the new ones, the old ones still add them ------------------------------------------------------------
scene()
add("COPY_ROTATION")
add("COPY_LOCATION")
add("COPY_SCALE")
add("COPY_ANGLE")
add("COPY_POSITION")
cs = rig.bone_constraints("Follower")
assert [c["type"] for c in cs] == ["COPY_ROTATION", "COPY_LOCATION", "COPY_SCALE", "COPY_ROTATION", "COPY_LOCATION"], cs
for c in cs[:3] + cs[4:]:
    assert (c["target_space"], c["owner_space"]) == ("WORLD", "WORLD") and not c["use_offset"], c
    assert c["mix_mode"] == "REPLACE" and c["name"] in ("Copy Rotation", "Copy Location", "Copy Scale"), c
# COPY_ANGLE as the old Copy Angle: the target's turn added, in Local Space.
assert (cs[3]["target_space"], cs[3]["owner_space"], cs[3]["mix_mode"]) == ("LOCAL", "LOCAL", "ADD"), cs[3]
try:
    rig.bone_constraint_set("Follower", 0, target_space="CUSTOM")
    raise AssertionError("an unknown space is refused")
except ValueError:
    pass

# --- Copy Rotation, World to World: Lead's angle on screen, whatever Base_R does --------------------------------
scene()
add("COPY_ROTATION")
pose(base_r=-0.4)
assert close(wrap(on_screen("Follower") - on_screen("Lead")), 0.0), (on_screen("Follower"), on_screen("Lead"))
pose(base_r=0.9, lead_angle=-1.2)
assert close(wrap(on_screen("Follower") - on_screen("Lead")), 0.0), "still, Base_R turned the other way"
# Invert: the other way on screen.
rig.bone_constraint_set("Follower", 0, invert=True)
pose(base_r=0.9, lead_angle=-1.2)
assert close(wrap(on_screen("Follower") + on_screen("Lead")), 0.0), (on_screen("Follower"), on_screen("Lead"))
# Influence half way, the nearer way round.
rig.bone_constraint_set("Follower", 0, invert=False, influence=0.0)
pose(base_r=0.9, lead_angle=-1.2)
alone = on_screen("Follower")
rig.bone_constraint_set("Follower", 0, influence=0.5)
pose(base_r=0.9, lead_angle=-1.2)
assert close(wrap(on_screen("Follower") - (alone + wrap(on_screen("Lead") - alone) / 2)), 0.0)

# --- Copy Rotation, World to World, Add: Lead's angle on screen on top of its own, as much of it as Influence says,
# whichever way round its own angle lies (it went the long way round where the two together passed half a turn)
scene()
add("COPY_ROTATION", mix_mode="ADD")
for own in (-2.5, -1.5, -0.5, 0.5, 1.5, 2.5):
    for part in (0.25, 0.5, 1.0):
        rig.bone_constraint_set("Follower", 0, influence=0.0)
        pose(lead_angle=0.4, own_angle=own)
        alone = on_screen("Follower")
        rig.bone_constraint_set("Follower", 0, influence=part)
        pose(lead_angle=0.4, own_angle=own)
        assert close(wrap(on_screen("Follower") - (alone + part * on_screen("Lead"))), 0.0), \
            (own, part, alone, on_screen("Lead"), on_screen("Follower"))

# --- Copy Rotation, Local to Local, Add: the old Copy Angle, a gear with Factor 2 ---------------------------------
scene()
add("COPY_ROTATION", target_space="LOCAL", owner_space="LOCAL", mix_mode="ADD", factor=2.0)
pose(lead_angle=0.5, base_r=0.0, own_angle=0.1)
f = bone("Follower")
# Its own 0.1, and twice Lead's 0.5: on top of Base_R (unturned) as it rests.
rest = on_screen("Base_R") + f["setup_angle"]
assert close(wrap(on_screen("Follower") - (rest + 0.1 + 2 * 0.5)), 0.0), on_screen("Follower")
# Past half a turn it keeps turning on (no nearer way round for kept values).
pose(lead_angle=1.4, base_r=0.0, own_angle=0.0)
assert close(wrap(on_screen("Follower") - (rest + 2.8)), 0.0), "2.8 radians on, not the short way back"
# On screen a whole turn looks like none, so at full Influence the short way back would pass; half way shows it.
# Lead's 1.8 doubled is 3.6, past half a turn (pi): half of it is 1.8 on, where half the short way back (3.6 less a
# whole turn) would be 1.34 the other way.
rig.bone_constraint_set("Follower", 0, influence=0.5)
pose(lead_angle=1.8, base_r=0.0, own_angle=0.0)
assert close(wrap(on_screen("Follower") - (rest + 1.8)), 0.0), ("half of 3.6 on, not half the short way back",
                                                                 on_screen("Follower"), rest + 1.8)
rig.bone_constraint_set("Follower", 0, influence=1.0)
rig.bone_constraint_set("Follower", 0, invert=True)
pose(lead_angle=0.5, base_r=0.0, own_angle=0.1)
assert close(wrap(on_screen("Follower") - (rest + 0.1 - 1.0)), 0.0), "inverted"
# Replace, Local to Local (twin arms): its own keys give way to Lead's change.
rig.bone_constraint_set("Follower", 0, invert=False, mix_mode="REPLACE")
pose(lead_angle=0.5, base_r=0.0, own_angle=0.3)
assert close(wrap(on_screen("Follower") - (rest + 0.5)), 0.0), on_screen("Follower")

# --- Copy Location: Head/Tail, Axis, Invert, Offset, Factor --------------------------------------------------------
scene()
add("COPY_LOCATION", head_tail=1.0)
pose()
assert close(bone("Follower")["head"], bone("Lead")["tail"]), "on Lead's tail"
rig.bone_constraint_set("Follower", 0, head_tail=0.0, use_y=False)
rig.bone_constraint_set("Follower", 0, enabled=False)
pose()
own = bone("Follower")["head"]
rig.bone_constraint_set("Follower", 0, enabled=True)
pose()
assert close(bone("Follower")["head"], (bone("Lead")["head"][0], own[1])), "sideways only"
# Local to Local with Offset (the old Its Move), its X the other way and twice as far.
rig.bone_constraint_set("Follower", 0, use_y=True, target_space="LOCAL", owner_space="LOCAL", use_offset=True,
                        invert_x=True, factor=2.0, enabled=False)
pose(lead_pos=(0.3, 0.2), base_r=0.0)
own = bone("Follower")["head"]
rig.bone_constraint_set("Follower", 0, enabled=True)
pose(lead_pos=(0.3, 0.2), base_r=0.0)
f = bone("Follower")
# Measured in Base_R's frame: its own place plus (-0.6, 0.4) there.
base = bone("Base_R")
ang = on_screen("Base_R")
d = (f["head"][0] - own[0], f["head"][1] - own[1])
local = (d[0] * math.cos(-ang) - d[1] * math.sin(-ang), d[0] * math.sin(-ang) + d[1] * math.cos(-ang))
assert close(local, (-0.6, 0.4), 1e-3), local
# Local With Parent: Lead's place in Base_L, taken as Follower's place in Base_R.
rig.bone_constraint_set("Follower", 0, target_space="LOCAL_WITH_PARENT", owner_space="LOCAL_WITH_PARENT",
                        use_offset=False, invert_x=False)
pose(lead_pos=(0.3, 0.2), base_r=0.5)
lead_pos = bone("Lead")["position"]
f = bone("Follower")
ang = on_screen("Base_R")
d = (f["head"][0] - base["head"][0], f["head"][1] - base["head"][1])
local = (d[0] * math.cos(-ang) - d[1] * math.sin(-ang), d[0] * math.sin(-ang) + d[1] * math.cos(-ang))
# (Base_R's frame along it: what a position is in for a parent of no stretch.)
assert close(local, lead_pos, 1e-3), (local, lead_pos)

# --- Copy Scale: World, Power, Offset, Additive ---------------------------------------------------------------------
scene()
add("COPY_SCALE")
pose(lead_scale=(1.0, 1.5))
assert close(along("Follower"), 1.5), along("Follower")
rig.bone_constraint_set("Follower", 0, power=2.0)
pose(lead_scale=(1.0, 1.5))
assert close(along("Follower"), 2.25), along("Follower")
rig.bone_constraint_set("Follower", 0, power=1.0, target_space="LOCAL", owner_space="LOCAL", use_offset=True)
rig.select_bone("Follower")
doc.frame_current = 10
rig.bone_set("Follower", scale=(1.0, 2.0))
pose(lead_scale=(1.0, 1.5))
assert close(along("Follower"), 3.0), ("multiplied", along("Follower"))
rig.bone_constraint_set("Follower", 0, use_add=True)
pose(lead_scale=(1.0, 1.5))
assert close(along("Follower"), 2.5), ("added", along("Follower"))
rig.bone_constraint_set("Follower", 0, use_add=False, use_offset=False, use_make_uniform=True)
pose(lead_scale=(4.0, 1.0))
assert close(along("Follower"), 2.0), ("the mean of 4 and 1", along("Follower"))

# --- Delay, World: where Lead was 3 frames ago --------------------------------------------------------------------
scene()
add("COPY_LOCATION", delay=3)
doc.frame_current = 4
rig.bone_set("Lead", position=(bone("Lead")["setup_position"][0] + 1.0, bone("Lead")["setup_position"][1]))
doc.frame_current = 10
rig.bone_set("Lead", position=(bone("Lead")["setup_position"][0] + 2.0, bone("Lead")["setup_position"][1]))
doc.frame_current = 7
doc.frame_current = 4
then = bone("Lead")["head"]
doc.frame_current = 7
assert close(bone("Follower")["head"], then), (bone("Follower")["head"], then)

# Copy Rotation, World, delayed: Lead's angle as it was 3 frames ago, not as it is now (its angle keyed, so the two
# differ; a Copy Location of its head alone never reads the angle).
scene()
add("COPY_ROTATION", delay=3)
lead_setup = bone("Lead")["setup_angle"]
doc.frame_current = 4
rig.bone_set("Lead", angle=lead_setup + 0.5)
doc.frame_current = 10
rig.bone_set("Lead", angle=lead_setup + 1.2)
doc.frame_current = 7
now = on_screen("Lead")
doc.frame_current = 4
then = on_screen("Lead")
doc.frame_current = 7
assert abs(wrap(now - then)) > 0.1, (now, then)
assert close(wrap(on_screen("Follower") - then), 0.0), ("Lead's angle 3 frames ago", on_screen("Follower"), then, now)

# --- Saved and opened as set; old files as they were ---------------------------------------------------------------
scene()
add("COPY_ROTATION", target_space="LOCAL", owner_space="LOCAL", mix_mode="ADD", factor=0.5, invert=True, delay=2)
add("COPY_LOCATION", target_space="LOCAL_WITH_PARENT", owner_space="WORLD", use_x=False, invert_y=True,
    use_offset=True, head_tail=0.25)
add("COPY_SCALE", power=0.5, use_make_uniform=True, use_offset=True, use_add=True)
before = rig.bone_constraints("Follower")
path = str(pathlib.Path(tempfile.mkdtemp()) / "copy.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}
rig = next(l for l in layers.all() if l.type == "BONE")
assert rig.bone_constraints("Follower") == before, (rig.bone_constraints("Follower"), before)

# An old Copy Angle (a negative Factor) and an old Copy Scale pose as they did.
scene()
add("COPY_ROTATION", target_space="LOCAL", owner_space="LOCAL", mix_mode="ADD", factor=0.75, invert=True)
add("COPY_SCALE", target_space="LOCAL", owner_space="LOCAL", use_offset=True, power=2.0)
pose(lead_angle=0.4, lead_scale=(1.0, 1.6), base_r=0.2, own_angle=0.1)
want_angle, want_along = on_screen("Follower"), along("Follower")
assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
with zipfile.ZipFile(path) as z:
    data = json.loads(z.read("document.json"))


def make_old(value):
    if isinstance(value, dict):
        if value.get("type") in ("COPY_ROTATION", "COPY_SCALE"):
            for k in ("target_space", "owner_space", "mix_add", "invert", "use_offset", "power"):
                value.pop(k, None)
            if value["type"] == "COPY_ROTATION":
                value["type"], value["factor"] = "COPY_ANGLE", -0.75
            else:
                # The old Copy Scale kept its Power in Factor: 2 there must open as Power 2.
                value["factor"] = 2.0
        for v in value.values():
            make_old(v)
    elif isinstance(value, list):
        for v in value:
            make_old(v)


make_old(data)
old = path.replace("copy.oanim", "old.oanim")
with zipfile.ZipFile(old, "w") as z:
    z.writestr("document.json", json.dumps(data))
assert ops.wm.open_mainfile(filepath=old, confirmed="1") == {'FINISHED'}
rig = next(l for l in layers.all() if l.type == "BONE")
cs = rig.bone_constraints("Follower")
assert cs[0]["invert"] and cs[0]["factor"] == 0.75 and cs[0]["mix_mode"] == "ADD", cs[0]
assert cs[1]["use_offset"] and cs[1]["power"] == 2.0 and cs[1]["target_space"] == "LOCAL", cs[1]
doc.frame_current = 11
doc.frame_current = 10
assert close(wrap(on_screen("Follower") - want_angle), 0.0) and close(along("Follower"), want_along), \
    (on_screen("Follower"), want_angle, along("Follower"), want_along)

print("copy constraints: ok")
