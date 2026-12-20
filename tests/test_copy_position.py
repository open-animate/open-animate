"""Copy Location (once Copy Position) goes to where its target's base is in World Space, Influence the way there,
whatever its parents do; Local Space for both with Offset (the old Its Move) copies the target's move from its setup
pose instead, which files saved before Copy Position could go to its target keep. An old To Target's Factor opens as
its Influence.

Run with:  OpenAnimate --background --python tests/test_copy_position.py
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
doc.frame_current = 0

assert ops.layer.new_bone() == {'FINISHED'}
rig = layers.active
ops.armature.bone_add(name="head", head_x="0", head_y="0", tail_x="0", tail_y="2", parent="")
ops.armature.bone_add(name="eye", head_x="0.5", head_y="1", tail_x="0.5", tail_y="1.1", parent="head")
ops.armature.bone_add(name="target", head_x="3", head_y="1", tail_x="3", tail_y="1.2", parent="")
rig.select_bone("eye")
assert ops.armature.constraint_add(type="COPY_LOCATION", bone="eye") == {'FINISHED'}
rig.bone_constraint_set("eye", 0, target="target")
c = rig.bone_constraints("eye")[0]
assert not c["follow_move"] and c["factor"] == 1.0, c
assert c["type"] == "COPY_LOCATION" and c["target_space"] == "WORLD" and c["owner_space"] == "WORLD", c


def bone(name):
    return next(b for b in rig.bones if b["name"] == name)


def close(a, b, eps=1e-4):
    return math.dist(a, b) < eps


doc.frame_current = 10
doc.frame_current = 10
assert close(bone("eye")["head"], bone("target")["head"]), ("it goes to the target", bone("eye")["head"])
# Whatever its parent does, and wherever the target goes.
rig.bone_set("head", angle=0.7)
rig.bone_set("target", position=(2.0, -1.5))
doc.frame_current = 11
doc.frame_current = 10
assert close(bone("eye")["head"], bone("target")["head"]), ("still on it", bone("eye")["head"], bone("target")["head"])
# Influence: part of the way.
rig.bone_constraint_set("eye", 0, enabled=False)
doc.frame_current = 10
own = bone("eye")["head"]
rig.bone_constraint_set("eye", 0, enabled=True, influence=0.5)
doc.frame_current = 10
half = [(a + b) / 2 for a, b in zip(own, bone("target")["head"])]
assert close(bone("eye")["head"], half), ("halfway", bone("eye")["head"], half)
# (Influence is keyable: back to all of it on the same frame.)
rig.bone_constraint_set("eye", 0, influence=1.0)
# On the setup frame nothing acts.
doc.frame_current = 0
assert close(bone("eye")["head"], (0.5, 1.0))

# Its Move: the target's move from its setup is added to its own place (a control bone).
rig.bone_constraint_set("eye", 0, follow_move=True)
doc.frame_current = 20
rig.bone_set("head", angle=bone("head")["setup_angle"])
rig.bone_set("target", position=(3.5, 1.0))
doc.frame_current = 21
doc.frame_current = 20
# The target moved 0.5 from its setup: so does the eye, from its own place (in its parent's axes).
assert abs(math.dist(bone("eye")["head"], (0.5, 1.0)) - 0.5) < 1e-4, ("it copies the move", bone("eye")["head"])

# Saved; and files saved before Copy Position could go to its target keep copying the move.
path = str(pathlib.Path(tempfile.mkdtemp()) / "copy_position.oanim")
rig.bone_constraint_set("eye", 0, follow_move=False, factor=0.5)
assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}
rig = next(l for l in layers.all() if l.type == "BONE")
assert not rig.bone_constraints("eye")[0]["follow_move"]
with zipfile.ZipFile(path) as z:
    data = json.loads(z.read("document.json"))


def strip(value):
    if isinstance(value, dict):
        # As saved before Copy Location: no spaces, the old Copy Position's switch and name.
        if value.get("type") == "COPY_LOCATION":
            value["type"] = "COPY_POSITION"
            for k in ("target_space", "owner_space", "use_offset", "use_x", "use_y", "invert_x", "invert_y"):
                value.pop(k, None)
            value["follow_move"] = old_move
        elif "follow_move" in value:
            value.pop("follow_move", None)
        for v in value.values():
            strip(v)
    elif isinstance(value, list):
        for v in value:
            strip(v)


def old_file(move):
    global old_move
    old_move = move
    copied = json.loads(json.dumps(data))
    if move is None:
        # Saved before Copy Position had its switch at all.
        old_move = None
        strip(copied)
        for v in _constraints(copied):
            v.pop("follow_move", None)
    else:
        strip(copied)
    old = path.replace("copy_position.oanim", "old.oanim")
    with zipfile.ZipFile(old, "w") as z:
        z.writestr("document.json", json.dumps(copied))
    assert ops.wm.open_mainfile(filepath=old, confirmed="1") == {'FINISHED'}
    return next(l for l in layers.all() if l.type == "BONE")


def _constraints(value):
    if isinstance(value, dict):
        if value.get("type") in ("COPY_POSITION", "COPY_LOCATION"):
            yield value
        for v in value.values():
            yield from _constraints(v)
    elif isinstance(value, list):
        for v in value:
            yield from _constraints(v)


rig = old_file(None)
c = rig.bone_constraints("eye")[0]
assert c["follow_move"] and c["factor"] == 0.5 and c["use_offset"], ("an older file keeps copying the move", c)
assert c["target_space"] == "LOCAL" and c["owner_space"] == "LOCAL", c
rig = old_file(False)
c = rig.bone_constraints("eye")[0]
assert not c["follow_move"] and c["target_space"] == "WORLD" and not c["use_offset"], c
assert c["factor"] == 1.0 and abs(c["influence"] - 0.5) < 1e-6, ("To Target's Factor is its Influence now", c)

print("copy position: ok")
