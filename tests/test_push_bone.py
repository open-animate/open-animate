"""Push Bone: a Dynamics constraint also feels another bone's own movement (a slider's knob, say), as though its own base
had moved and turned so, while staying where it is.

Run with:  OpenAnimate --background --python tests/test_push_bone.py
"""

import json
import math
import pathlib
import tempfile
import zipfile

import _oanim
import oanim

oanim.data.document.auto_freeze_keys = False
doc = oanim.data.document
doc.frame_end = 60
FIN = {'FINISHED'}
arm = oanim.ops.armature


def new_rig():
    doc.frame_current = 0
    assert oanim.ops.layer.new_bone() == FIN
    return oanim.data.layers.active


def add(name, head, tail, parent=""):
    assert arm.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                        parent=parent) == FIN


def spring(rig, bone, inertia=0.8, **values):
    rig.select_bone(bone)
    assert arm.constraint_add(type="DYNAMICS", bone=bone) == FIN
    rig.bone_constraint_set(bone, 0, angle_spring={"settle_speed": 0.6, "bounce": 0.4, "inertia": inertia}, **values)


def key(rig, bone, channel, frames):
    """Keys `channel` (position, angle) of a bone: {frame: change from the setup}."""
    path = f'bones["{bone}"].{channel}'
    doc.frame_current = 0
    rest = next(b for b in rig.bones if b["name"] == bone)[channel]
    for frame, change in frames.items():
        doc.frame_current = frame
        value = rest + change if channel == "angle" else (rest[0] + change[0], rest[1] + change[1])
        rig.bone_set(bone, **{channel: value})
        rig.keyframe_insert(path, frame)


def bone(rig, name):
    return next(b for b in rig.bones if b["name"] == name)


def direction(b):
    return math.atan2(b["tail"][1] - b["head"][1], b["tail"][0] - b["head"][0])


def swing(rig, name, against=None, frames=range(1, 46)):
    """How far the bone is from where it rests (less how far `against` has turned) on each frame."""
    doc.frame_current = 0
    rest = direction(bone(rig, name))
    base = direction(bone(rig, against)) if against else 0.0
    out = []
    for frame in frames:
        doc.frame_current = frame
        turned = direction(bone(rig, against)) - base if against else 0.0
        out.append(math.remainder(direction(bone(rig, name)) - rest - turned, math.tau))
    return out


def far(a, b):
    return max(abs(x - y) for x, y in zip(a, b))


def most(a):
    return max(abs(x) for x in a)


MOVE = {1: (0, 0), 5: (0, 0), 11: (-0.4, 0.1), 30: (-0.4, 0.1)}
TURN = {1: 0.0, 5: 0.0, 11: 0.5, 30: 0.5}

# --- As though its base had moved: the same swing as hair whose base really did, itself staying put -----------------
real = new_rig()
add("base", (0, 0), (1, 0))
add("hair", (0, 0), (0, 1), "base")
add("tip", (0, 1), (0, 1.5), "hair")
key(real, "base", "position", MOVE)
spring(real, "hair")
spring(real, "tip")
moved, moved_tip = swing(real, "hair"), swing(real, "tip")
assert most(moved) > 0.05 and most(moved_tip) > 0.1, "it does swing"

pushed = new_rig()
add("base", (0, 0), (1, 0))
add("hair", (0, 0), (0, 1), "base")
add("tip", (0, 1), (0, 1.5), "hair")
add("slider", (3, 3), (4, 3))
key(pushed, "slider", "position", MOVE)
spring(pushed, "hair", target="slider")
spring(pushed, "tip")
c = pushed.bone_constraints("hair")[0]
assert (c["target"], c["push_position"], c["push_rotation"]) == ("slider", 1.0, 1.0), "1 and 1 to start with"
got, got_tip = swing(pushed, "hair"), swing(pushed, "tip")
assert far(got, moved) < 1e-4, ("the swing of a base that moves so", far(got, moved))
assert far(got_tip, moved_tip) < 1e-4, ("and the strand below it is thrown with it", far(got_tip, moved_tip))
for frame in (1, 8, 11, 20, 45):
    doc.frame_current = frame
    assert math.dist(bone(pushed, "hair")["head"], (0, 0)) < 1e-6, "its base stays where it is"
assert abs(swing(pushed, "hair", frames=[60])[0]) < 5e-3, "it settles where it rests, the slider still pushed over"

# The same on any frame, however it is come to.
doc.frame_current = 0
doc.frame_current = 9
straight = direction(bone(pushed, "hair"))
doc.frame_current = 40
doc.frame_current = 9
assert abs(direction(bone(pushed, "hair")) - straight) < 1e-6

# --- Push Position: how many times over, the other way below 0, not at all at 0, and keyed --------------------------
small = {f: (x * 0.1, y * 0.1) for f, (x, y) in MOVE.items()}
key(pushed, "slider", "position", small)
pushed.bone_constraint_set("hair", 0, push_position=10.0)
assert far(swing(pushed, "hair"), moved) < 1e-3, "10 times a tenth"
pushed.bone_constraint_set("hair", 0, push_position=1.0)
once = swing(pushed, "hair")
pushed.bone_constraint_set("hair", 0, push_position=-1.0)
back = swing(pushed, "hair")
assert once[8] * back[8] < 0 and abs(once[8] + back[8]) < 0.1 * abs(once[8]), "below 0 swings it the other way"
pushed.bone_constraint_set("hair", 0, push_position=0.0)
assert most(swing(pushed, "hair")) < 1e-6 and most(swing(pushed, "tip")) < 1e-6, "0 isn't felt"
path = 'bones["hair"].constraints[0].push_position'
for frame, value in ((1, 0.0), (7, 0.0), (8, 10.0)):
    doc.frame_current = frame
    pushed.bone_constraint_set("hair", 0, push_position=value)
    pushed.keyframe_insert(path, frame)
    pushed.keyframe_set(path, frame, interp="STEP")
late = swing(pushed, "hair")
assert most(late[:7]) < 1e-6 and most(late[7:]) > 0.02, "keyed, it starts being felt on its key"
for frame in (1, 7, 8):
    pushed.keyframe_delete(path, frame)
doc.frame_current = 0
pushed.bone_constraint_set("hair", 0, push_position=1.0)
key(pushed, "slider", "position", MOVE)

# Limits of the settings: numbers only, within reach.
pushed.bone_constraint_set("hair", 0, push_position=1e9, push_rotation=-1e9)
c = pushed.bone_constraints("hair")[0]
assert (c["push_position"], c["push_rotation"]) == (100.0, -100.0)
pushed.bone_constraint_set("hair", 0, push_position=1.0, push_rotation=1.0)

# A bone of the strand with a Push Bone of its own feels that one instead.
pushed.bone_constraint_set("tip", 0, target="slider", push_position=0.0, push_rotation=0.0)
assert far(swing(pushed, "hair"), moved) < 1e-4 and far(swing(pushed, "tip"), moved_tip) > 0.02
pushed.bone_constraint_set("tip", 0, target="")
assert far(swing(pushed, "tip"), moved_tip) < 1e-4

# --- Push Rotation: as though its parent had turned, its aim staying ------------------------------------------------
real2 = new_rig()
add("base", (0, 0), (1, 0))
add("hair", (0, 0), (0, 1), "base")
key(real2, "base", "angle", TURN)
spring(real2, "hair")
turned = swing(real2, "hair", against="base")
assert most(turned) > 0.05
spun = new_rig()
add("hair", (0, 0), (0, 1))
add("dial", (3, 3), (4, 3))
key(spun, "dial", "angle", TURN)
spring(spun, "hair", target="dial")
got = swing(spun, "hair")
assert far(got, turned) < 1e-4, ("trails as behind a parent that turns so", far(got, turned))
spun.bone_constraint_set("hair", 0, push_rotation=0.0)
assert most(swing(spun, "hair")) < 1e-6, "its turn alone moves nothing of Position's"
spun.bone_constraint_set("hair", 0, push_rotation=2.0)
assert most(swing(spun, "hair")) > 1.5 * most(turned)

# --- Only its own movement: what carries the Push Bone isn't felt again ---------------------------------------------
carried = new_rig()
add("head", (0, 0), (0, 1))
add("hair", (0, 1), (0, 2), "head")
add("slider", (1, 1), (2, 1), "head")
key(carried, "head", "angle", TURN)
key(carried, "head", "position", MOVE)
spring(carried, "hair")
alone = swing(carried, "hair")
carried.bone_constraint_set("hair", 0, target="slider")
assert far(swing(carried, "hair"), alone) < 1e-4, "a head carrying both swings the hair once"
# (Its position is along the head it hangs from: this is across the hair.)
key(carried, "slider", "position", {f: (y, x) for f, (x, y) in MOVE.items()})
both = far(swing(carried, "hair"), alone)
assert both > 0.05, ("the slider's own move is felt as well", both)

# --- A controller: its knob's movement ------------------------------------------------------------------------------
dial = new_rig()
add("hair", (0, 0), (0, 1))
add("knob", (3, 3), (3, 3.5))
dial.select_bone("knob")
assert arm.bone_convert(type="CONTROLLER_2D") == FIN
dial.bone_set("knob", contain_knob=False)
assert bone(dial, "knob")["type"] == "CONTROLLER_2D"
spring(dial, "hair", target="knob", push_position=4.0)
for frame, x in ((1, 0), (5, 0), (11, -20), (30, -20)):
    doc.frame_current = frame
    dial.bone_set("knob", knob=(x, 0))
    dial.keyframe_insert('bones["knob"].position', frame)
got = swing(dial, "hair")
assert most(got) > 0.03, ("the hair swings as the knob slides", most(got))
assert got[8] < 0, "and trails to the right as it goes left"
assert abs(got[-1]) < 0.02, "then settles"

# --- A Push Bone that swings itself: its swing is felt, whichever comes first in the list ----------------------------
chain = new_rig()
add("ribbon", (0, 0), (0, 1))
add("body", (5, 0), (5, 1))
add("tail", (5, 1), (5, 2), "body")
key(chain, "body", "position", MOVE)
spring(chain, "tail")
spring(chain, "ribbon", target="tail")
assert most(swing(chain, "ribbon")) > 0.03, "the ribbon feels the tail swing"
chain.bone_constraint_set("ribbon", 0, push_rotation=0.0)
assert most(swing(chain, "ribbon")) < 1e-4, "which only turns"
chain.bone_constraint_set("ribbon", 0, push_rotation=1.0)
# Round in a circle, neither waits for the other: no hang, and nothing wild.
chain.bone_constraint_set("tail", 0, target="ribbon")
assert all(math.isfinite(a) for a in swing(chain, "ribbon") + swing(chain, "tail"))
# Hanging from what it pushes.
loop = new_rig()
add("hair", (0, 0), (0, 1))
add("bead", (0, 1), (0, 1.5), "hair")
spring(loop, "hair", target="bead")
spring(loop, "bead")
key(loop, "bead", "position", {1: (0, 0), 5: (0, 0), 9: (0, 0.3), 30: (0, 0.3)})
assert all(math.isfinite(a) for a in swing(loop, "hair") + swing(loop, "bead"))

# --- Live: dragging the slider on a frame swings the hair in real time ----------------------------------------------
doc.frame_current = 0
live = new_rig()
add("hair", (0, 0), (0, 1))
add("slider", (3, 3), (4, 3))
spring(live, "hair", target="slider")
doc.frame_current = 10
rest = direction(bone(live, "hair"))
x, y = bone(live, "slider")["position"]
_oanim.dynamics_live_tick(1 / 60)
angles = []
for i in range(300):
    if i < 12:
        live.bone_set("slider", position=(x - 0.03 * (i + 1), y))
        doc.frame_current = doc.frame_current
    running, now = _oanim.dynamics_live_tick(1 / 60)
    angles.append(now["hair"] - rest)
assert running and most(angles) > 0.03, ("it swings as the slider is dragged", most(angles))
assert abs(angles[-1]) < 0.01, "and settles while it is held there"
doc.frame_current = 11
doc.frame_current = 0

# --- Kept by copying, symmetrizing, undo and files ------------------------------------------------------------------
pair = new_rig()
add("head", (0, 0), (0, 1))
add("lock_L", (0.5, 1), (0.5, 0), "head")
add("slider_L", (2, 2), (3, 2), "head")
spring(pair, "lock_L", target="slider_L", push_position=3.0, push_rotation=0.5)
pair.select_bone("lock_L")
pair.select_bone("slider_L", extend=True)
assert arm.symmetrize() == FIN
c = pair.bone_constraints("lock_R")[0]
assert (c["target"], c["push_position"], c["push_rotation"]) == ("slider_R", 3.0, 0.5), c["target"]

with tempfile.TemporaryDirectory() as folder:
    path = pathlib.Path(folder) / "push.oanim"
    pair_name, pushed_name = pair.name, pushed.name
    before = swing(pushed, "hair")
    doc.frame_current = 0
    assert oanim.ops.wm.save_as_mainfile(filepath=str(path)) == FIN
    assert oanim.ops.wm.open_mainfile(filepath=str(path), confirmed="1") == FIN
    doc = oanim.data.document
    by_name = {l.name: l for l in oanim.data.layers}
    c = by_name[pair_name].bone_constraints("lock_L")[0]
    assert (c["target"], c["push_position"], c["push_rotation"]) == ("slider_L", 3.0, 0.5)
    assert far(swing(by_name[pushed_name], "hair"), before) < 1e-3, "swings the same once opened again"
    doc.frame_current = 0

    # A file from before Push Bone: none, and 1 for each.
    old = pathlib.Path(folder) / "old.oanim"
    with zipfile.ZipFile(path) as a, zipfile.ZipFile(old, "w") as b:
        for item in a.namelist():
            data = a.read(item)
            if item.endswith(".json"):
                def strip(j):
                    if isinstance(j, dict):
                        if "angle_spring" in j:
                            j = {k: v for k, v in j.items() if not k.startswith("push_")}
                            j["target"] = 0
                        return {k: strip(v) for k, v in j.items()}
                    return [strip(v) for v in j] if isinstance(j, list) else j
                data = json.dumps(strip(json.loads(data))).encode()
            b.writestr(item, data)
    assert oanim.ops.wm.open_mainfile(filepath=str(old), confirmed="1") == FIN
    doc = oanim.data.document
    by_name = {l.name: l for l in oanim.data.layers}
    c = by_name[pair_name].bone_constraints("lock_L")[0]
    assert (c["target"], c["push_position"], c["push_rotation"]) == ("", 1.0, 1.0)
    assert most(swing(by_name[pushed_name], "hair")) < 1e-6

# --- What is typed past a slider's range (its field takes it) is saved and opened as it is ------------------------------------
TYPED = {"push_position": 250.0, "push_rotation": -180.0, "wind_catch": 20.0, "wind_gusts": 5.0, "wind_gust_speed": 30.0,
         "wind_turbulence": 4.0}
assert oanim.ops.wm.read_homefile(confirmed="1") == FIN
doc = oanim.data.document
rig = new_rig()
add("hair", (0, 0), (0, 1))
spring(rig, "hair", own_wind=True)
rig.bone_constraint_set("hair", 0, push_position=2.0, push_rotation=3.0, wind_catch=2.0, wind_gusts=.5, wind_gust_speed=2.0,
                        wind_turbulence=.5)
with tempfile.TemporaryDirectory() as folder:
    path, typed = pathlib.Path(folder) / "a.oanim", pathlib.Path(folder) / "b.oanim"
    assert oanim.ops.wm.save_copy(filepath=str(path)) == FIN
    found = []
    with zipfile.ZipFile(path) as a, zipfile.ZipFile(typed, "w") as b:
        for item in a.namelist():
            data = a.read(item)
            if item == "document.json":
                def put(j):
                    if isinstance(j, dict):
                        if "angle_spring" in j:
                            found.append(set(TYPED) - set(j))
                            j.update(TYPED)
                        for v in j.values():
                            put(v)
                    elif isinstance(j, list):
                        for v in j:
                            put(v)
                whole = json.loads(data)
                put(whole)
                data = json.dumps(whole).encode()
            b.writestr(item, data)
    assert found == [set()], found
    assert oanim.ops.wm.open_mainfile(filepath=str(typed), confirmed="1") == FIN
    c = next(l for l in oanim.data.layers.all() if l.type == "BONE").bone_constraints("hair")[0]
    assert {k: c[k] for k in TYPED} == TYPED, {k: c[k] for k in TYPED}

print("push bone ok", both)
