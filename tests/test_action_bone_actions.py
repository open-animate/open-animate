"""Action bone actions: an action named after a bone. Its keyed angle maps the
bone's angle anywhere else to a frame of the action, whose changes from frame 0 are added on top.
A " 2" action covers turning the other way. The added amounts never become data: saving, undo
and keying keep the plain values.

Run with:  OpenAnimate --background --python tests/test_action_bone_actions.py
"""

import json
import pathlib
import zipfile
import tempfile

import oanim

doc = oanim.data.document
layers = oanim.data.layers
doc.frame_current = 0

oanim.ops.layer.new_bone()
rig = layers.active
oanim.ops.armature.bone_add(name="dial", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
oanim.ops.layer.new()
face = layers.active
oanim.ops.layer.move_to_group(group=str(rig.id))
layers.active = rig
rig.select_bone("dial")


def dial(angle):
    rig.bone_set("dial", angle=angle)
    doc.frame_current = doc.frame_current + 1  # record and evaluate
    doc.frame_current = doc.frame_current - 1


# --- Make the action bone action: the dial turns to 1.0 by frame 10, moving the face to x = 2 ----------
assert oanim.ops.anim.action_new(name="dial", action_bone="1") == {'FINISHED'} and doc.action == "dial"
doc.frame_current = 10
rig.bone_set("dial", angle=1.0)
face.location_x = 2.0
doc.frame_current = 0
assert oanim.ops.anim.action_set(name="") == {'FINISHED'}

# --- Turning the dial anywhere plays the action that far -----------------------------------------
# Even before the dial has any key on the mainline: it works at once, while turning.
doc.frame_current = 20
assert rig.keyframes('bones["dial"].angle') == []
rig.bone_set("dial", angle=0.5)
doc.frame_current = doc.frame_current  # a sync, as the app does every frame
assert abs(face.location_x - 1.0) < 1e-3, ("unkeyed bone", face.location_x)
oanim.ops.armature.select_none()  # an undo step records (keys) the turn; still applied
assert abs(face.location_x - 1.0) < 1e-3, ("after recording", face.location_x)
oanim.ops.armature.select_all()
dial(0.5)
assert abs(face.location_x - 1.0) < 1e-3, face.location_x
dial(1.0)
assert abs(face.location_x - 2.0) < 1e-3, face.location_x
dial(3.0)
assert abs(face.location_x - 2.0) < 1e-3, "past the end it holds the last frame"
dial(-0.5)
assert abs(face.location_x) < 1e-3, "the other way: nothing (that's the \" 2\" action's job)"

# Turning the bone without changing frame (as dragging it does) applies at once.
rig.bone_set("dial", angle=0.25)
doc.frame_current = doc.frame_current  # a sync, as the app does every frame
assert abs(face.location_x - 0.5) < 1e-3, face.location_x
rig.bone_set("dial", angle=0.75)
doc.frame_current = doc.frame_current
assert abs(face.location_x - 1.5) < 1e-3, face.location_x

# Its fields show the live value, the action bone action in their Affected By while it plays into them.
assert face.field_state("position")[1], face.field_state("position")
assert not face.field_state("opacity")[1], "the action doesn't touch its opacity"
rig.bone_set("dial", angle=0.0)
doc.frame_current = doc.frame_current
assert not face.field_state("position")[1], "the dial at rest plays nothing"
rig.bone_set("dial", angle=0.75)
doc.frame_current = doc.frame_current

# The added amount isn't data: the face's own position is still 0.
dial(0.5)
assert face.keyframes("position") == [], "no keys from action bone actions"
path = str(pathlib.Path(tempfile.mkdtemp(prefix="oanim_action_bones_")) / "action_bones.oanim")
assert oanim.ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
assert oanim.ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}
doc = oanim.data.document
rig = next(l for l in oanim.data.layers if l.type == "BONE")
face = rig.children[0]
assert abs(face.location_x - 1.0) < 1e-3, "worked out again on opening, not saved in"
doc.frame_current = 0
assert abs(face.location_x) < 1e-6, "the setup pose is untouched"
doc.frame_current = 20

# Undo doesn't add it twice.
oanim.data.layers.active = rig
oanim.ops.anim.keys_select_all()
oanim.ops.ed.undo()
assert abs(face.location_x - 1.0) < 1e-3, face.location_x

# Keying the face while the dial is turned keys its own value, not the action bone part.
oanim.data.layers.active = face
face.location_y = 0.5
doc.frame_current = 21
doc.frame_current = 20
keys = face.keyframes("position")
assert keys and abs(keys[-1]["value"][0]) < 1e-4, keys
assert abs(face.location_x - 1.0) < 1e-3

# --- " 2": the other direction ------------------------------------------------------------------
oanim.data.layers.active = rig
doc.frame_current = 0
assert oanim.ops.anim.action_new(name="dial", action_bone="1") == {'FINISHED'} and doc.action == "dial 2"
doc.frame_current = 10
rig.bone_set("dial", angle=-1.0)
face.location_x = -4.0
doc.frame_current = 0
oanim.ops.anim.action_set(name="")
doc.frame_current = 30
dial(-0.5)
assert abs(face.location_x + 2.0) < 1e-3, face.location_x
assert oanim.ops.anim.action_new(name="dial", action_bone="1") == {'CANCELLED'}, "both directions exist"

# --- A bone the action moves, with no keys of its own, moves its points too --------------------------
doc.frame_current = 0
layers.active = rig
oanim.ops.armature.bone_add(name="jaw", head_x="0", head_y="-1", tail_x="1", tail_y="-1", parent="")
oanim.ops.layer.new()
lip = layers.active
oanim.ops.layer.move_to_group(group=str(rig.id))
lip.add_curve([(0.5, -1.0), (0.5, -1.5)])
oanim.ops.mesh.select_all()
rig.select_bone("jaw")
assert oanim.ops.weight.assign(weight="1") == {'FINISHED'}
layers.active = rig
assert oanim.ops.anim.action_set(name="dial") == {'FINISHED'}
doc.frame_current = 10
rig.bone_set("jaw", position=(0.0, -2.0))
doc.frame_current = 0
assert oanim.ops.anim.action_set(name="") == {'FINISHED'}
assert rig.keyframes('bones["jaw"].position') == [], "no mainline keys: only the action moves it"
doc.frame_current = 40
dial(1.0)
jaw = next(b for b in rig.bones if b["name"] == "jaw")
assert abs(jaw["head"][1] + 2.0) < 1e-3, jaw["head"]
assert abs(lip.evaluated()[0][0][1] + 2.0) < 1e-3, ("its point follows", lip.evaluated()[0])
# Dragging that bone moves it at once, even the first time, before it has keys: the action bone action's
# offset must not take in the move.
rig.select_bone("jaw")
assert rig.move_bone_ends((0.3, 0.0))
doc.frame_current = doc.frame_current  # a sync, as the app does every frame while dragging
jaw = next(b for b in rig.bones if b["name"] == "jaw")
assert abs(jaw["head"][0] - 0.3) < 1e-3 and abs(jaw["head"][1] + 2.0) < 1e-3, ("first move", jaw["head"])
doc.frame_current = 41  # records the move
doc.frame_current = 40
jaw = next(b for b in rig.bones if b["name"] == "jaw")
assert abs(jaw["head"][0] - 0.3) < 1e-3 and abs(jaw["head"][1] + 2.0) < 1e-3, ("kept", jaw["head"])
# On the setup frame an action bone plays nothing: it is the rig at rest.
doc.frame_current = 0
rig.bone_set("dial", angle=1.0)
doc.frame_current = doc.frame_current
jaw = next(b for b in rig.bones if b["name"] == "jaw")
assert abs(jaw["head"][1] + 1.0) < 1e-3, ("frame 0: the jaw stays at rest", jaw["head"])
rig.bone_set("dial", angle=0.0)

# --- Dragged past its last frame, an action bone holds that frame --------------------------------------
# A half-turn action (as a mouth's open bone, pointing up and turned down): one drag of the tip round
# past the end keeps turning that way, so the action holds its end instead of flipping to the start.
import math
oanim.ops.armature.bone_add(name="knob", head_x="0", head_y="3", tail_x="1", tail_y="3", parent="")
oanim.ops.layer.new()
slider = layers.active
oanim.ops.layer.move_to_group(group=str(rig.id))
layers.active = rig
rig.select_bone("knob")
assert oanim.ops.anim.action_new(name="knob", action_bone="1") == {'FINISHED'} and doc.action == "knob"
doc.frame_current = 10
rig.bone_set("knob", angle=-math.pi)
slider.location_x = 3.0
doc.frame_current = 0
assert oanim.ops.anim.action_set(name="") == {'FINISHED'}
doc.frame_current = 60
layers.active = rig
oanim.ops.armature.select_none()
rig.select_bone("knob", part="TAIL")
steps = [math.radians(-d) for d in range(0, 235, 15)]  # clockwise, past -180 to -225 degrees
assert rig.drag_bone_ends([(math.cos(a) - 1.0, math.sin(a)) for a in steps])
doc.frame_current = doc.frame_current
knob = next(b for b in rig.bones if b["name"] == "knob")
assert abs(knob["angle"] - steps[-1]) < 1e-3, ("kept turning the same way", knob["angle"])
assert abs(slider.location_x - 3.0) < 1e-3, ("holds the last frame", slider.location_x)

# --- R past the action's end, then back the other way: the bones it drives come back -----------------
# A drag puts the bones back as they were when it began every update, their action bone offsets too; the
# replay takes those off first, so turning back past the start doesn't keep the end pose. Alone in a
# new file: with another action bone action playing, its offsets were taken off anyway.
import _oanim

assert oanim.ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
doc = oanim.data.document
doc.frame_current = 0
oanim.ops.layer.new_bone()
rig = oanim.data.layers.active
oanim.ops.armature.bone_add(name="lever", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
oanim.ops.armature.bone_add(name="chin", head_x="0", head_y="-2", tail_x="1", tail_y="-2", parent="")
oanim.ops.armature.select_none()
rig.select_bone("lever")
assert oanim.ops.anim.action_new(name="lever", action_bone="1") == {'FINISHED'} and doc.action == "lever"
doc.frame_current = 10
rig.bone_set("lever", angle=1.0)
rig.bone_set("chin", position=(0.0, -2.5))
doc.frame_current = 0
assert oanim.ops.anim.action_set(name="") == {'FINISHED'}
doc.frame_current = 40
oanim.ops.armature.select_none()
rig.select_bone("lever")


def chin_y():
    return next(b for b in rig.bones if b["name"] == "chin")["position"][1]


assert abs(chin_y() + 2.0) < 1e-4, chin_y()
_oanim.debug_rotate_bones(rig.id, [20, 45, 90, 150])  # past the end (1.0 rad, 57 degrees)
assert abs(chin_y() + 2.5) < 1e-4, ("the action's end", chin_y())
_oanim.debug_rotate_bones(rig.id, [-30, -150, -170])  # back past the start, the other way
assert abs(chin_y() + 2.0) < 1e-4, ("clamped at the start, not left at the end", chin_y())

# --- Clear (Alt G / R / S) takes away a bone's own change only ------------------------------------------
# A bone an action bone moves goes back to where the action bone puts it, not to its setup (which would key
# a change cancelling the action bone action); the action bone itself goes back to its rest.


def chin_pos():
    return next(b for b in rig.bones if b["name"] == "chin")["position"]


rig.bone_set("lever", angle=1.0)
doc.frame_current = doc.frame_current
assert abs(chin_y() + 2.5) < 1e-4, chin_y()
rig.bone_set("chin", position=(0.3, -2.8))
doc.frame_current = doc.frame_current
oanim.ops.armature.select_none()
rig.select_bone("chin")
assert oanim.ops.armature.clear_location() == {'FINISHED'}
assert all(abs(a - b) < 1e-4 for a, b in zip(chin_pos(), (0.0, -2.5))), ("where the lever puts it", chin_pos())
doc.frame_current = 41
doc.frame_current = 40
assert all(abs(a - b) < 1e-4 for a, b in zip(chin_pos(), (0.0, -2.5))), ("and it stays there", chin_pos())
oanim.ops.armature.select_none()
rig.select_bone("lever")
assert oanim.ops.armature.clear_rotation() == {'FINISHED'}
doc.frame_current = doc.frame_current
assert abs(chin_y() + 2.0) < 1e-4, ("the action bone back at rest plays nothing", chin_y())

# --- Visibility (a yes/no setting) switches where its key is, never a blend ----------------------------
# A head turn that hides an eye at its last frame: on the mainline the eye shows until the bone turns
# that far, then hides, with no flicker in between (it was blended, and flipped on and off).
doc.frame_current = 0
assert doc.action == ""
layers.active = rig
oanim.ops.armature.bone_add(name="turn", head_x="0", head_y="-1", tail_x="1", tail_y="-1", parent="")
oanim.ops.layer.new()
eye = layers.active
oanim.ops.layer.move_to_group(group=str(rig.id))
eye = next(l for l in layers.all() if l.id == eye.id)
eye.add_curve([(0.0, 0.0), (1.0, 0.0), (1.0, 1.0)])
layers.active = rig
assert oanim.ops.anim.action_new(name="turn", action_bone="1") == {'FINISHED'} and doc.action == "turn"
doc.frame_current = 10
rig.bone_set("turn", angle=1.0)
layers.active = eye
oanim.ops.mesh.select_none()
eye.select_points([0])
assert oanim.ops.mesh.transform_selected(move_x="0.5") == {'FINISHED'}
layers.active = rig
eye.visible = False
assert oanim.ops.anim.keyframe_toggle(layer=str(eye.id), paths="visible") == {'FINISHED'}
doc.frame_current = 0
assert oanim.ops.anim.action_set(name="") == {'FINISHED'}
assert eye.keyframes("visible") == [], "the mainline has no keys of its own"
doc.frame_current = 30
shown = []
for k in range(0, 13):
    rig.bone_set("turn", angle=k * 0.1)
    doc.frame_current = doc.frame_current  # a sync
    shown.append(eye.visible)
assert shown == [True] * 10 + [False] * 3, shown

# Clear Location (Alt G) takes away a point's own change only: back where the action bone action puts it.
rig.bone_set("turn", angle=1.0)
doc.frame_current = doc.frame_current
layers.active = eye
oanim.ops.mesh.select_none()
eye.select_points([0])
action_bones_pos = eye.points[0][:2]
assert abs(action_bones_pos[0] - 0.5) < 1e-4, ("the action bone action moves the point", action_bones_pos)
assert oanim.ops.mesh.transform_selected(move_x="0.2", move_y="0.1") == {'FINISHED'}
assert oanim.ops.mesh.clear_location() == {'FINISHED'}
assert all(abs(a - b) < 1e-4 for a, b in zip(eye.points[0][:2], action_bones_pos)), eye.points[0]
doc.frame_current = 31
doc.frame_current = 30
assert all(abs(a - b) < 1e-4 for a, b in zip(eye.points[0][:2], action_bones_pos)), ("and it stays there", eye.points[0])

# --- A dynamic bone hanging from bones an action bone action moves follows them on every frame --------------
# (the simulation works each frame's pose out with the action bone actions playing, not from keys alone).
oanim.ops.wm.read_homefile(confirmed="1")
layers = oanim.data.layers
doc = oanim.data.document
doc.frame_current = 0
oanim.ops.layer.new_bone()
rig = layers.active
oanim.ops.armature.bone_add(name="head", head_x="0", head_y="0", tail_x="0", tail_y="1", parent="")
oanim.ops.armature.bone_add(name="strand", head_x="0", head_y="1", tail_x="0", tail_y="2", parent="head")
oanim.ops.armature.bone_add(name="turn", head_x="3", head_y="0", tail_x="4", tail_y="0", parent="")
rig.select_bone("strand")
assert oanim.ops.armature.constraint_add(type="DYNAMICS") == {'FINISHED'}
# The action bone action: turning "turn" by 1 turns the head by 1.2 (frame 10 of the action).
rig.select_bone("turn")
assert oanim.ops.anim.action_new(name="turn", action_bone="1") == {'FINISHED'}
doc.frame_current = 10
rig.bone_set("turn", angle=1.0)
rig.bone_set("head", angle=1.2)
doc.frame_current = 0
assert oanim.ops.anim.action_set(name="") == {'FINISHED'}
# The mainline: the turn bone turned on frame 8 (turning the head over frames 0 to 8), then held.
doc.frame_current = 8
rig.select_bone("turn")
assert oanim.ops.armature.rotate(angle=str(math.degrees(1.0)), posing="1") == {'FINISHED'}


def strand_off(frame):
    """How far dynamics put the strand's tip from where its keys (and the action bone action) put it."""
    doc.frame_current = frame
    live = next(b for b in rig.bones if b["name"] == "strand")["tail"]
    keyed = next(b for b in rig.bones_keyed if b["name"] == "strand")["tail"]
    return abs(live[0] - keyed[0]) + abs(live[1] - keyed[1])


swing = [strand_off(f) for f in range(1, 61)]
assert max(swing[:12]) > 0.05, ("it swings as the head turns", swing[:12])
assert swing[-1] < 0.02, ("and settles back onto the turned head once it stops", swing[-10:])

# --- Scripts from before smart bones became action bones keep working -------------------------------
doc.frame_current = 0
oanim.ops.anim.action_set(name="")
rig = next(l for l in layers.all() if l.type == "BONE")
layers.active = rig
oanim.ops.armature.bone_add(name="old_dial", head_x="5", head_y="5", tail_x="6", tail_y="5", parent="")
assert oanim.ops.anim.action_new(name="old_dial", smart="1") == {'FINISHED'} and doc.action == "old_dial"
assert next(a for a in rig.actions if a["name"] == "old_dial")["kind"] == "ACTION_BONE"
assert rig.smart_actions_playing == rig.action_bone_actions_playing

# --- A setup an edit under an action left out of its range opens as it was saved ---------------------------------------
# (What is shown is the setup with the action on top, so an edit there can put the setup past its limits: held to them
# on opening, the layer showed differently on every frame.)
oanim.ops.wm.read_homefile(confirmed="1")
doc.frame_current = 0
oanim.ops.layer.new_bone()
rig = layers.active
oanim.ops.armature.bone_add(name="dial", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
oanim.ops.layer.new()
face = layers.active
face.add_curve([(0, 0), (1, 0), (1, 1)])
oanim.ops.mesh.select_all()
oanim.ops.layer.move_to_group(group=str(rig.id))
oanim.ops.layer.new()
layers.active.name = "other"
layers.active.add_curve([(0.8, 0), (1.5, 0), (1.5, 1), (0.8, 1)], closed=True, fill=True)
oanim.ops.layer.move_to_group(group=str(rig.id))
layers.active = face
face.add_curve([(0, 0), (1, 0), (1, 1), (0, 1)], closed=True, fill=True)
assert oanim.ops.object.modifier_add(type="BOOLEAN", targets="other") == {'FINISHED'}
boolean = [i for i, m in enumerate(face.modifiers) if m["type"] == "BOOLEAN"][0]
layers.active = rig
oanim.ops.armature.bone_add(name="tail", head_x="3", head_y="0", tail_x="4", tail_y="0", parent="")
assert oanim.ops.armature.constraint_add(type="DYNAMICS", bone="tail") == {'FINISHED'}
layers.active = rig
rig.select_bone("dial")
assert oanim.ops.anim.action_new(name="dial", action_bone="1") == {'FINISHED'}
doc.frame_current = 10
rig.bone_set("dial", angle=1.0)
face.opacity = 0.1
face.mean_radius = 0.1
layers.active = rig
for path in ('bones["tail"].constraints[0].influence', 'bones["tail"].constraints[0].angle_spring.bounce'):
    assert oanim.ops.anim.keyframe_toggle(layer=str(rig.id), paths=path) == {'FINISHED'}, path
rig.bone_constraint_set("tail", 0, influence=0.1, angle_spring={"bounce": 0.1})
assert oanim.ops.anim.keyframe_toggle(layer=str(face.id), paths="modifiers[%d].targets[0].smoothing" % boolean) == {'FINISHED'}
layers.active = face
oanim.ops.object.modifier_boolean_set(index=str(boolean), target="other", smoothing="0.2")
layers.active = rig
doc.frame_current = 0
assert oanim.ops.anim.action_set(name="") == {'FINISHED'}
doc.frame_current = 20
dial(1.0)
doc.auto_key = False  # (its edits go to the setup)
face.opacity = 1.0
face.mean_radius = 1.0
rig.bone_constraint_set("tail", 0, influence=1.0, angle_spring={"bounce": 0.9})
oanim.ops.armature.select_none()


def seen(rig, layer):
    out = []
    for f in (0, 5, 10, 20, 30):
        doc.frame_current = f
        dynamics = rig.bone_constraints("tail")[0]
        out += [layer.opacity, layer.mean_radius, dynamics["influence"], dynamics["angle_spring"]["bounce"],
                layer.modifiers[boolean]["target_settings"][0]["smoothing"]]
    return out


before = seen(rig, face)
print("setup past its range:", [round(v, 3) for v in before])
assert max(before) > 1.5, ("the edit put a setup past its range", before)
path = str(pathlib.Path(tempfile.mkdtemp()) / "range.oanim")
assert oanim.ops.wm.save_copy(filepath=path) == {'FINISHED'}
name, rig_name = face.name, rig.name
assert oanim.ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}
after = seen(layers[rig_name], layers[name])
assert all(abs(a - b) < 1e-4 for a, b in zip(before, after)), ("opened differently", before, after)
# (A damaged file's silly one is held to a few times the range all the same.)
with zipfile.ZipFile(path) as z:
    parts = {n: z.read(n) for n in z.namelist()}
document = json.loads(parts["document.json"])


def damage(value):
    if isinstance(value, dict):
        if "radius_keys_actions" in value:
            value["radius"] = 1e30
        for v in value.values():
            damage(v)
    elif isinstance(value, list):
        for v in value:
            damage(v)


damage(document)
parts["document.json"] = json.dumps(document).encode()
with zipfile.ZipFile(path, "w") as z:
    for n, data in parts.items():
        z.writestr(n, data)
assert oanim.ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}
silly = seen(layers[rig_name], layers[name])[1]
assert 1 < silly < 1000, ("a damaged file's radius", silly)
pathlib.Path(path).unlink()
pathlib.Path(path).parent.rmdir()

# A bone's bend and Depth, and a spring's Limit, keyed only in an action: there after opening, and in a pasted copy.
oanim.ops.wm.read_homefile(confirmed="1")
doc.frame_current = 0
doc.auto_key = True
oanim.ops.layer.new_bone()
rig = layers.active
rig.name = "rig"
for x, bone in ((0, "dial"), (3, "arm")):
    oanim.ops.armature.bone_add(name=bone, head_x=str(x), head_y="0", tail_x=str(x + 1), tail_y="0", parent="")
assert oanim.ops.armature.bendy_set(bone="arm") == {'FINISHED'}
assert oanim.ops.armature.constraint_add(type="DYNAMICS", bone="arm") == {'FINISHED'}
rig.bone_constraint_set("arm", 0, angle_spring={"limit": 0.3, "use_limit": True})
rig.select_bone("dial")
assert oanim.ops.anim.action_new(name="dial", action_bone="1") == {'FINISHED'}
doc.frame_current = 10
rig.bone_set("dial", angle=1.0)
assert oanim.ops.armature.curve_handle_set(bone="arm", end="TAIL", x="3.7", y="0.4") == {'FINISHED'}
for path in ('bones["arm"].depth', 'bones["arm"].constraints[0].angle_spring.limit'):
    assert oanim.ops.anim.keyframe_toggle(layer=str(rig.id), paths=path) == {'FINISHED'}, path
rig.bone_constraint_set("arm", 0, angle_spring={"limit": 1.2})
doc.frame_current = 0
assert oanim.ops.anim.action_set(name="", layer=str(rig.id)) == {'FINISHED'}
doc.frame_current = 20
rig.bone_set("dial", angle=1.0)
doc.frame_current = 21  # (the knob's key is recorded)
doc.frame_current = 20
doc.auto_key = False  # (the Limit's edit goes to its setup: under 0)
rig.bone_constraint_set("arm", 0, angle_spring={"limit": 0.5})
oanim.ops.armature.select_none()


def bends(rig):
    out = []
    for f in (0, 10, 20):
        doc.frame_current = f
        arm = next(b for b in rig.bones if b["name"] == "arm")
        out += [v for k, v in sorted(arm.items()) if k.startswith("curve_") and isinstance(v, float)]
        out.append(rig.bone_constraints("arm")[0]["angle_spring"]["limit"])
    return out


def action_keys(rig):
    layers.active = rig
    assert oanim.ops.anim.action_set(name="dial", layer=str(rig.id)) == {'FINISHED'}
    keys = [len(rig.keyframes('bones["arm"].' + name)) for name in ("depth", "curve_tail_turn", "curve_tail_reach")]
    oanim.ops.anim.action_set(name="", layer=str(rig.id))
    return keys


before, keyed = bends(rig), action_keys(rig)
assert all(n > 0 for n in keyed) and min(before) < 0, (keyed, before)
path = str(pathlib.Path(tempfile.mkdtemp()) / "bend.oanim")
assert oanim.ops.wm.save_copy(filepath=path) == {'FINISHED'}
assert oanim.ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}
after = bends(layers["rig"])
assert all(abs(a - b) < 1e-4 for a, b in zip(before, after)), ("a bend keyed in an action", before, after)
assert action_keys(layers["rig"]) == keyed, (action_keys(layers["rig"]), keyed)
pathlib.Path(path).unlink()
pathlib.Path(path).parent.rmdir()

# A layer hidden by a key and by an action too stays hidden, with no key made as frames go by with Auto Keying on.
oanim.ops.wm.read_homefile(confirmed="1")
doc.frame_current = 0
doc.auto_key = True
oanim.ops.layer.new_bone()
rig = layers.active
oanim.ops.armature.bone_add(name="dial", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
oanim.ops.layer.new()
face = layers.active
face.add_curve([(0, 0), (1, 0), (1, 1)])
oanim.ops.layer.move_to_group(group=str(rig.id))
layers.active = rig
rig.select_bone("dial")
assert oanim.ops.anim.action_new(name="dial", action_bone="1") == {'FINISHED'}
doc.frame_current = 10
rig.bone_set("dial", angle=1.0)
if not face.keyframes("visible"):
    oanim.ops.anim.keyframe_toggle(layer=str(face.id), paths="visible")
face.visible = False
doc.frame_current = 0
oanim.ops.anim.action_set(name="", layer=str(rig.id))
oanim.ops.anim.keyframe_toggle(layer=str(face.id), paths="visible")
doc.frame_current = 15
oanim.ops.anim.keyframe_toggle(layer=str(face.id), paths="visible")
face.visible = False
doc.frame_current = 20
rig.bone_set("dial", angle=1.0)
doc.frame_current = 30
keys = [(k["frame"], k["value"]) for k in face.keyframes("visible")]
rig.bone_set("dial", angle=0.0)
shown = []
for f in range(0, 41):
    doc.frame_current = f
    shown.append(face.visible)
assert [(k["frame"], k["value"]) for k in face.keyframes("visible")] == keys == [(0, 1.0), (15, 0.0)], (
    keys, face.keyframes("visible"))
assert shown == [f < 15 for f in range(0, 41)], shown

print("Action bone action tests passed")
