"""Keep Poses (the ViewportActionPanel's checkbox for moves on the setup frame): the move changes only
the setup pose; every key on another frame, in the mainline and every action, is worked out again so
it shows the same pose. Points, their handles and bones.

Run with:  OpenAnimate --background --python tests/test_keep_poses.py
"""

import math

import oanim

layers = oanim.data.layers
doc = oanim.data.document
doc.frame_current = 0


def close(a, b, eps=1e-4):
    return all(abs(x - y) < eps for x, y in zip(a, b))


# A rig: a bone, and a line inside it.
assert oanim.ops.layer.new_bone() == {'FINISHED'}
rig = layers.active
oanim.ops.armature.bone_add(name="arm", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
oanim.ops.layer.new()
art = layers.active
art.add_curve([(2.0, 0.0), (3.0, 1.0), (4.0, 0.0)])
assert oanim.ops.layer.move_to_group(group=str(rig.id)) == {'FINISHED'}
art = next(l for l in layers.all() if l.id == art.id)
doc.frame_current = 1
doc.frame_current = 0


def point(i):
    return tuple(art.points[i][:2])


def handles(i):
    return art.curve_handles(0)[i][1:]


def arm():
    b = next(b for b in rig.bones if b["name"] == "arm")
    return tuple(b["position"]) + (b["angle"],)


# Poses: frame 10 in the mainline, frame 5 in an action.
layers.active = art
doc.frame_current = 10
art.select_points([1])
oanim.ops.mesh.translate(move_x="0.5", move_y="0.25")
oanim.ops.mesh.rotate(angle="40")  # turns point 1's handles too
assert oanim.ops.anim.keyframe_insert() == {'FINISHED'}
layers.active = rig
rig.bone_set("arm", angle=0.5, position=(0.4, -0.3))
doc.frame_current = 11
doc.frame_current = 10
posed_point, posed_handles, posed_arm = point(1), handles(1), arm()
assert oanim.ops.anim.action_new(name="wave") == {'FINISHED'}
doc.frame_current = 5
rig.bone_set("arm", angle=1.0)
doc.frame_current = 6
doc.frame_current = 5
action_arm = arm()
assert oanim.ops.anim.action_set(name="") == {'FINISHED'}

# --- Points on the setup frame, Keep Poses on: the other frames stay -------------------------------
doc.frame_current = 0
layers.active = art
oanim.ops.mesh.select_all()  # an undo step, for the panel's redo to start from
setup_before = point(1)
assert oanim.ops.mesh.translate(move_x="0", move_y="1", setup="1", keep_poses="1") == {'FINISHED'}
assert close(point(1), (setup_before[0], setup_before[1] + 1)), "the setup moved"
last = oanim.wm.last_operation()
assert last[0] == "mesh.translate" and last[1]["keep_poses"] == "1" and last[1]["setup"] == "1", last
# Off in the panel: the same move, and the poses move with the setup as before.
assert oanim.wm.redo_last(move_x="0", move_y="1", setup="1", keep_poses="0") == "FINISHED"
doc.frame_current = 10
assert close(point(1), (posed_point[0], posed_point[1] + 1)), "keys hold changes: they move with it"
doc.frame_current = 0
oanim.ops.ed.undo()
assert close(point(1), setup_before)
# On again: frame 10's pose stays.
assert oanim.ops.mesh.translate(move_x="0", move_y="1", setup="1", keep_poses="1") == {'FINISHED'}
doc.frame_current = 10
assert close(point(1), posed_point), ("frame 10's pose stays", point(1), posed_point)
doc.frame_current = 0

# Turned on the setup frame: the handles keyed on frame 10 keep their shape too.
art.select_points(range(art.point_count), False)
art.select_points([1])
assert oanim.ops.mesh.rotate(angle="30", setup="1", keep_poses="1") == {'FINISHED'}
doc.frame_current = 10
got = handles(1)
assert close(got[0], posed_handles[0], 1e-3) and close(got[1], posed_handles[1], 1e-3), (got, posed_handles)
doc.frame_current = 0

# --- Bones: moved and turned on the setup frame, Keep Poses on ------------------------------------
layers.active = rig
rig.select_bone("arm")
assert oanim.ops.armature.translate(move_x="0.3", move_y="0.2", posing="0", keep_poses="1") == {'FINISHED'}
assert oanim.ops.armature.rotate(angle="15", posing="0", keep_poses="1") == {'FINISHED'}
assert oanim.wm.last_operation()[1]["keep_poses"] == "1"
# (A channel with no keys has no pose of its own to keep: it follows the setup, as an unkeyed point does.)
doc.frame_current = 10
assert close(arm(), posed_arm), ("the mainline's pose stays", arm(), posed_arm)
doc.action = "wave"
doc.frame_current = 5
assert abs(arm()[2] - action_arm[2]) < 1e-4, ("and the action's angle, keyed there", arm(), action_arm)
doc.action = ""

# Off: the old way, the poses follow the setup.
doc.frame_current = 0
assert oanim.ops.armature.rotate(angle="15", posing="0", keep_poses="0") == {'FINISHED'}
doc.frame_current = 10
assert abs(arm()[2] - (posed_arm[2] + math.radians(15))) < 1e-4, (arm(), posed_arm)

# --- Action bone actions: their keys are offsets added as the bone turns, left as they are ----------------
oanim.ops.wm.read_homefile(confirmed="1")
layers = oanim.data.layers
doc = oanim.data.document
doc.frame_current = 0
oanim.ops.layer.new_bone()
rig = layers.active
# The face hangs on root; the dial, far off, only plays its action bone action.
oanim.ops.armature.bone_add(name="root", head_x="0", head_y="0", tail_x="1", tail_y="0.5", parent="")
oanim.ops.armature.bone_add(name="dial", head_x="9", head_y="9", tail_x="10", tail_y="9", parent="")
oanim.ops.layer.new()
face = layers.active
face.add_curve([(0, 0), (1, 0), (1, 1)])
oanim.ops.layer.move_to_group(group=str(rig.id))
face = next(l for l in layers.all() if l.id == face.id)
doc.frame_current = 1
doc.frame_current = 0
# Turned to 1, the dial lifts point 1 by 1.
layers.active = rig
rig.select_bone("dial")
assert oanim.ops.anim.action_new(name="dial", action_bone="1") == {'FINISHED'}
doc.frame_current = 10
rig.bone_set("dial", angle=1.0)
layers.active = face
face.select_points(range(3), False)
face.select_points([1])
oanim.ops.mesh.translate(move_x="0", move_y="1")
doc.frame_current = 0
assert oanim.ops.anim.action_set(name="") == {'FINISHED'}
# Frame 20: the dial turned, and point 1 keyed there too.
doc.frame_current = 20
layers.active = rig
rig.bone_set("dial", angle=1.0)
rig.select_bone("dial")
oanim.ops.anim.keyframe_insert()
layers.active = face
face.select_points(range(3), False)
face.select_points([1])
oanim.ops.mesh.translate(move_x="0.5", move_y="0")
face.select_points(range(3))
oanim.ops.anim.keyframe_insert()


def played(frame=20):
    doc.frame_current = frame
    return face.evaluated()[0][1]


was = played()
doc.frame_current = 0
layers.active = face
face.select_points(range(3), False)
face.select_points([1])
assert oanim.ops.mesh.translate(move_x="0", move_y="-0.4", setup="1", keep_poses="1") == {'FINISHED'}
assert close(played(), was), ("frame 20 plays as it did: the move comes off its key once", played(), was)
# The action bone turned on the setup frame: what it plays at frame 20 stays.
doc.frame_current = 0
layers.active = rig
rig.select_bone("dial")
assert oanim.ops.armature.rotate(angle="20", posing="0", keep_poses="1") == {'FINISHED'}
assert close(played(), was, 1e-3), ("its action still plays as far", played(), was)

# --- Keys pasted onto the setup frame: the pose becomes the setup, the other frames keep theirs --------
oanim.ops.wm.read_homefile(confirmed="1")
layers = oanim.data.layers
doc = oanim.data.document
doc.frame_current = 0
oanim.ops.layer.new_bone()
rig = layers.active
oanim.ops.armature.bone_add(name="arm", head_x="5", head_y="0", tail_x="6", tail_y="0", parent="")
oanim.ops.layer.new()
loose = layers.active
loose.add_curve([(0.0, 0.0), (1.0, 0.5), (2.0, 0.0)])
for frame, dy, angle in ((10, 0.4, 0.5), (20, 0.9, 1.1)):
    doc.frame_current = frame
    layers.active = loose
    loose.select_points(range(3), False)
    loose.select_points([1])
    oanim.ops.mesh.translate(move_x="0.1", move_y=str(dy))
    layers.active = rig
    rig.select_bone("arm")
    rig.bone_set("arm", angle=angle)
    oanim.ops.anim.keyframe_insert()


def pose(frame):
    doc.frame_current = frame
    return tuple(loose.points[1][:2]), next(b for b in rig.bones if b["name"] == "arm")["angle"]


poses = {f: pose(f) for f in (10, 20)}
doc.frame_current = 10
loose.selected = True
rig.selected = True
layers.active = loose
assert oanim.ops.anim.keys_select(frame_start="10", frame_end="10", layers="%d,%d" % (loose.id, rig.id)) == {'FINISHED'}
assert oanim.ops.anim.keys_copy() == {'FINISHED'}
doc.frame_current = 0
assert oanim.ops.anim.keys_paste() == {'FINISHED'}
assert oanim.wm.undo_history()[0][-1] == "Paste Keys as the Setup Pose"
setup = pose(0)
assert close(setup[0], poses[10][0]) and abs(setup[1] - poses[10][1]) < 1e-5, ("frame 10's pose is the setup", setup)
for f in (10, 20):
    now = pose(f)
    assert close(now[0], poses[f][0]) and abs(now[1] - poses[f][1]) < 1e-5, ("frame %d keeps its pose" % f, now, poses[f])

# --- What a posed bone hangs from has no keys, so it goes along with its setup on every frame: the posed bone stays where it was --
import random

BENT = lambda b: math.atan2(b["tail"][1] - b["head"][1], b["tail"][0] - b["head"][0])


def bones_on(frame):
    doc.frame_current = frame
    out = {b["name"]: (b["head"][:2], BENT(b)) for b in layers.active.bones}
    doc.frame_current = 0
    return out


for seed in range(12):
    rng = random.Random(seed)
    oanim.ops.wm.read_homefile(confirmed="1")
    doc.frame_current, doc.auto_key, doc.auto_freeze_keys = 0, True, False
    oanim.ops.layer.new_bone()
    x, y, above = 0.0, 0.0, ""
    for name in ("A", "B", "C"):
        turn = rng.uniform(-1, 1)
        x, y = x + rng.uniform(-0.2, 0.2), y + rng.uniform(-0.2, 0.2)
        tail = (x + math.cos(turn), y + math.sin(turn))
        assert oanim.ops.armature.bone_add(name=name, head_x=str(x), head_y=str(y), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                           parent=above) == {'FINISHED'}
        oanim.ops.armature.select_none()
        (x, y), above = tail, name
    # (B with no keys, or only turned: then its place goes along with A, and its angle doesn't.)
    for frame in (10, 20):
        doc.frame_current = frame
        if seed % 2:
            layers.active.bone_set("B", angle=rng.uniform(-1.5, 1.5))
        layers.active.bone_set("C", angle=rng.uniform(-1.5, 1.5), position=(rng.uniform(-1, 2), rng.uniform(-1, 1)))
    doc.frame_current = 0
    was = {f: bones_on(f) for f in (10, 20)}
    oanim.ops.armature.select_none()
    layers.active.select_bone("A")
    if seed % 4 < 2:
        assert oanim.ops.armature.rotate(angle=str(rng.uniform(20, 60)), keep_poses="1") == {'FINISHED'}
    else:
        assert oanim.ops.armature.translate(move_x="0.3", move_y=str(rng.uniform(0.1, 0.5)), keep_poses="1") == {'FINISHED'}
    for f in (10, 20):
        now = bones_on(f)
        assert close(now["C"][0], was[f]["C"][0], 1e-3), ("C stays where it was posed", seed, f, now["C"], was[f]["C"])
        for name in ("B", "C") if seed % 2 else ("C",):
            off = abs(math.remainder(now[name][1] - was[f][name][1], 2 * math.pi))
            assert off < 1e-3, (name + " keeps its posed angle", seed, f, off)

# --- The bone with no keys has a Limit Angle it doesn't reach, or is in the bone layer around; the parent is keyed longer --------------
def rig_named(name):
    return next(l for l in layers.all() if l.name == name)


def bone_in(group, name, head, tail, parent=""):
    layers.active = rig_named(group)
    assert oanim.ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]),
                                       tail_y=str(tail[1]), parent=parent) == {'FINISHED'}
    oanim.ops.armature.select_none()


def posed_at(group):
    b = next(b for b in rig_named(group).bones if b["name"] == "Fore")
    return [rig_named(group).to_document(p) for p in (b["head"], b["tail"])]


for kind in ("limit", "group around", "group around, and one between", "longer"):
    for turned in (True, False):
        oanim.ops.wm.read_homefile(confirmed="1")
        doc.frame_current, doc.auto_key, doc.auto_freeze_keys = 0, True, False
        oanim.ops.layer.new_bone()
        layers.active.name = "Rig"
        bone_in("Rig", "Upper", (0, 0), (1, 0))
        group = "Rig"
        if kind in ("limit", "longer"):
            bone_in("Rig", "Fore", (1.1, .1), (2, .3), "Upper")
            if kind == "limit":
                layers.active.select_bone("Upper")
                assert oanim.ops.armature.constraint_add(type="LIMIT_ANGLE", bone="Upper") == {'FINISHED'}
        else:
            group, first = "In", "Fore" if kind == "group around" else "Root"
            layers.active = rig_named("Rig")
            oanim.ops.layer.new_bone()
            layers.active.name = "In"
            if layers.active.parent is None:
                assert oanim.ops.layer.move_to_group(group=str(rig_named("Rig").id)) == {'FINISHED'}
            bone_in("In", first, (1.1, .1), (2, .3))
            layers.active = rig_named("In")
            assert oanim.ops.armature.bone_parent_set(bone=first, parent="Upper",
                                                      parent_layer=str(rig_named("Rig").id)) == {'FINISHED'}
            if first == "Root":
                bone_in("In", "Fore", (2, .3), (2.8, .1), "Root")
        doc.frame_current = 10
        if kind == "longer":
            rig_named("Rig").bone_set("Upper", angle=.5, scale=(1, 1.5))
        at = next(b for b in rig_named(group).bones if b["name"] == "Fore")
        rig_named(group).bone_set("Fore", angle=at["angle"] + .8, position=(at["position"][0] + .3, at["position"][1] + .2))
        doc.frame_current = 9
        doc.frame_current = 10
        was = posed_at(group)
        doc.frame_current = 0
        layers.active = rig_named("Rig")
        oanim.ops.armature.select_none()
        rig_named("Rig").select_bone("Upper")
        if turned and kind != "longer":
            assert oanim.ops.armature.rotate(angle="40", keep_poses="1") == {'FINISHED'}
        else:
            assert oanim.ops.armature.translate(move_x=".3", move_y=".2", keep_poses="1") == {'FINISHED'}
        doc.frame_current = 10
        off = max(math.dist(p, q) for p, q in zip(was, posed_at(group)))
        assert off < 2e-3, (kind, turned, "the posed bone is off by", off)

# --- Only the parent's length changed, the posed bone at rest where it was: posed stretched, the parent holds it by its nearer end ------
for scale in ((1.5, 1), (.6, 1.2)):
    oanim.ops.wm.read_homefile(confirmed="1")
    doc.frame_current, doc.auto_key, doc.auto_freeze_keys = 0, True, False
    oanim.ops.layer.new_bone()
    layers.active.name = "Rig"
    bone_in("Rig", "Upper", (0, 0), (1, 0))
    bone_in("Rig", "Fore", (1.1, .1), (2, .3), "Upper")
    oanim.ops.armature.bone_relations_set(bone="Fore", keep_end_distance="1")
    doc.frame_current = 10
    rig_named("Rig").bone_set("Upper", scale=scale)
    at = next(b for b in rig_named("Rig").bones if b["name"] == "Fore")
    rig_named("Rig").bone_set("Fore", angle=at["angle"] + .8, position=(at["position"][0] + .3, at["position"][1] + .2))
    doc.frame_current = 9
    doc.frame_current = 10
    was = posed_at("Rig")
    doc.frame_current = 0
    rest = posed_at("Rig")
    oanim.ops.armature.select_none()
    rig_named("Rig").select_bone("Upper", part="TAIL")
    assert oanim.ops.armature.translate(move_x=".5", move_y="0", keep_poses="1") == {'FINISHED'}
    assert max(math.dist(p, q) for p, q in zip(rest, posed_at("Rig"))) < 1e-6
    doc.frame_current = 10
    off = max(math.dist(p, q) for p, q in zip(was, posed_at("Rig")))
    assert off < 1e-4, (scale, "the posed bone is off by", off)

# --- The same, with a bone between that has no keys: the posed one is further down ------------------------------------------------------
for scale in ((1.5, 1), (.6, 1.2)):
    oanim.ops.wm.read_homefile(confirmed="1")
    doc.frame_current, doc.auto_key, doc.auto_freeze_keys = 0, True, False
    oanim.ops.layer.new_bone()
    layers.active.name = "Rig"
    bone_in("Rig", "Upper", (0, 0), (1, 0))
    bone_in("Rig", "Fore", (1.1, .1), (2, .3), "Upper")
    bone_in("Rig", "Hand", (2, .3), (2.4, .3), "Fore")
    oanim.ops.armature.bone_relations_set(bone="Fore", keep_end_distance="1")
    doc.frame_current = 10
    rig_named("Rig").bone_set("Upper", scale=scale)
    at = next(b for b in rig_named("Rig").bones if b["name"] == "Hand")
    rig_named("Rig").bone_set("Hand", angle=at["angle"] + .8, position=(at["position"][0] + .3, at["position"][1] + .2))
    doc.frame_current = 9
    doc.frame_current = 10

    def hand():
        found = next(b for b in rig_named("Rig").bones if b["name"] == "Hand")
        return found["head"], found["tail"]

    was = hand()
    doc.frame_current = 0
    oanim.ops.armature.select_none()
    rig_named("Rig").select_bone("Upper", part="TAIL")
    assert oanim.ops.armature.translate(move_x=".5", move_y="0", keep_poses="1") == {'FINISHED'}
    doc.frame_current = 10
    off = max(math.dist(p, q) for p, q in zip(was, hand()))
    assert off < 1e-4, (scale, "further down, off by", off)

# --- An action bone whose parent is turned on frame 0: with the parent posed nowhere, what it plays stays on the same frame; with it posed
# --- on the mainline, its own action's keys take what the mainline's do ------------------------------------------------------------------
for drive in ("turn", "slide"):
    for parent_posed in (False, True) if drive == "turn" else (False,):
        oanim.ops.wm.read_homefile(confirmed="1")
        doc.frame_current, doc.auto_key, doc.auto_freeze_keys = 0, True, False
        oanim.ops.layer.new_bone()
        layers.active.name = "Rig"
        bone_in("Rig", "Arm", (0, 0), (1, 0))
        bone_in("Rig", "Dial", (1, 0), (2, 0), "Arm")
        bone_in("Rig", "Flap", (0, 3), (1, 3))
        layers.active = rig_named("Rig")
        layers.active.select_bone("Dial")
        if drive == "turn":
            assert oanim.ops.anim.action_new(name="Dial", action_bone="1") == {'FINISHED'}
        else:
            assert oanim.ops.armature.bone_drive_action_new(drive="SLIDE_X", side="0") == {'FINISHED'}
        doc.frame_current = 10
        rig_named("Rig").bone_set("Dial", **({"angle": 1.0} if drive == "turn" else {"position": (2.0, 0.0)}))
        rig_named("Rig").bone_set("Flap", angle=.8)
        doc.frame_current = 0
        assert oanim.ops.anim.action_set(name="") == {'FINISHED'}
        doc.frame_current = 10
        rig_named("Rig").bone_set("Dial", **({"angle": .5} if drive == "turn" else {"position": (1.5, 0.0)}))
        if parent_posed:
            rig_named("Rig").bone_set("Arm", angle=.2)
        doc.frame_current = 9
        doc.frame_current = 10

        def flap():
            return next(b for b in rig_named("Rig").bones if b["name"] == "Flap")["tail"]

        was = flap()
        assert was[1] > 3.1, (drive, "the action plays", was)
        doc.frame_current = 0
        layers.active = rig_named("Rig")
        oanim.ops.armature.select_none()
        rig_named("Rig").select_bone("Arm")
        assert oanim.ops.armature.rotate(angle="40", keep_poses="1") == {'FINISHED'}
        doc.frame_current = 10
        turned = math.radians(40)
        share = .8 * (.5 + turned) / (1 + turned) if parent_posed else .4 if drive == "turn" else .8 * .5
        assert math.dist(flap(), (math.cos(share), 3 + math.sin(share))) < 2e-3, (drive, parent_posed, "plays another frame", was, flap())

# --- A chain posed at other sizes, some of its bones with no keys between those that have: what is keyed whole stays, whatever above
# --- it is turned, moved or made longer on frame 0 ----------------------------------------------------------------------------------
def tip_of_chain(size, middle, spread, sheds):
    """Upper sized (and turned) on frame 10, Mid with no keys or a turn, Low and Hand below: Hand keyed whole."""
    oanim.ops.wm.read_homefile(confirmed="1")
    doc.frame_current, doc.auto_key, doc.auto_freeze_keys = 0, True, False
    oanim.ops.layer.new_bone()
    layers.active.name = "Rig"
    for name, head, tail, parent in (("Upper", (0, 0), (1, .2), ""), ("Mid", (1, .2), (1.9, -.1), "Upper"),
                                     ("Low", (1.9, -.1), (2.8, .3), "Mid"), ("Hand", (2.8, .3), (3.5, .3), "Low")):
        bone_in("Rig", name, head, tail, parent) if parent else bone_in("Rig", name, head, tail)
    layers.active = rig_named("Rig")
    if spread:
        assert oanim.ops.armature.bone_relations_set(bone="Mid", keep_end_distance="0") == {'FINISHED'}
        assert oanim.ops.armature.bone_relations_set(bone="Low", keep_end_distance="0") == {'FINISHED'}
    if sheds:
        assert oanim.ops.armature.bone_relations_set(bone="Low", inherit_scale="NONE") == {'FINISHED'}
    doc.frame_current = 10
    rig_named("Rig").bone_set("Upper", angle=.4, scale=size)
    if middle:
        rig_named("Rig").bone_set("Mid", angle=.2)
    rig_named("Rig").bone_set("Hand", angle=.5, position=(1.1, .3))
    doc.frame_current = 9


def hand_ends():
    doc.frame_current = 9
    doc.frame_current = 10
    hand = next(b for b in rig_named("Rig").bones if b["name"] == "Hand")
    return hand["head"], hand["tail"]


for size in ((1.3, 1.3), (1.3, 1.0), (.8, 1.4)):
    for middle, spread, sheds in ((False, False, False), (True, True, False), (True, False, True)):
        for what in ("turned", "moved", "longer"):
            tip_of_chain(size, middle, spread, sheds)
            was = hand_ends()
            doc.frame_current = 0
            layers.active = rig_named("Rig")
            oanim.ops.armature.select_none()
            rig_named("Rig").select_bone("Upper")
            done = (oanim.ops.armature.rotate(angle="40", keep_poses="1") if what == "turned" else
                    oanim.ops.armature.translate(move_x=".3", move_y=".2", keep_poses="1") if what == "moved" else
                    oanim.ops.armature.resize(scale="1.4", keep_poses="1"))
            assert done == {'FINISHED'}, what
            off = max(math.dist(a[:2], b[:2]) for a, b in zip(was, hand_ends()))
            assert off < 2e-3, ("a chain posed at another size", size, middle, spread, sheds, what, "off by", off)

# --- A bone made longer, one hanging beside it near its end and not at it: what that one carries stays put, keyed itself or not -----------
def beside(size, keyed):
    oanim.ops.wm.read_homefile(confirmed="1")
    doc.frame_current, doc.auto_key, doc.auto_freeze_keys = 0, True, False
    oanim.ops.layer.new_bone()
    layers.active.name = "Rig"
    bone_in("Rig", "Upper", (0, 0), (1, .2))
    bone_in("Rig", "Beside", (.8, .5), (1.3, .7), "Upper")
    bone_in("Rig", "Tip", (1.3, .7), (1.6, .7), "Beside")
    doc.frame_current = 10
    rig_named("Rig").bone_set("Upper", angle=.4, scale=size)
    if keyed:
        rig_named("Rig").bone_set("Beside", angle=.5, position=(.9, .4))
    rig_named("Rig").bone_set("Tip", angle=.5, position=(.6, .1))


def beside_ends():
    doc.frame_current = 9
    doc.frame_current = 10
    bones = {b["name"]: b for b in rig_named("Rig").bones}
    return bones["Tip"]["head"], bones["Tip"]["tail"], bones["Beside"]["setup_position"]


for size, keyed in (((1.5, 1.5), True), ((1.5, 1.0), True), ((1.5, 1.5), False), ((1.5, 1.0), False)):
    beside(size, keyed)
    was = beside_ends()
    doc.frame_current = 0
    layers.active = rig_named("Rig")
    oanim.ops.armature.select_none()
    rig_named("Rig").select_bone("Upper")
    assert oanim.ops.armature.resize(scale="1.3", keep_poses="1") == {'FINISHED'}
    now = beside_ends()
    assert math.dist(was[2][:2], now[2][:2]) < 1e-6, ("it isn't moved on frame 0", was[2], now[2])
    off = max(math.dist(a[:2], b[:2]) for a, b in zip(was, now))
    assert off < 2e-3, ("beside a bone made longer", size, keyed, off)

print("keep_poses: ok")
