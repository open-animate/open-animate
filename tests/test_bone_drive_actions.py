"""A regular or pin bone's Slide X, Slide Y and Size rows (the Bone tab's Actions): actions the bone plays as it slides
along its rest axes (X down the bone, Y across it) or sizes, each played as far as its keys in it go, an action each way;
Slide X can loop instead, one action once every Repeat Every slid. The bone's own keys there pick the frame and never
move it. Rows are added and taken away, letting go of an action keeps it, and the file keeps it all.

Run with:  OpenAnimate --background --python tests/test_bone_drive_actions.py
"""

import os
import tempfile

import oanim

ops, L = oanim.ops, oanim.data.layers


def scene():
    """A bone layer with "slider" standing up at (0, 3) (its X points up the page, its Y to the left) and a drawing
    inside, the bone picked."""
    global doc, rig_id, face_id
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.auto_key = True
    doc.auto_freeze_keys = False
    doc.frame_current = 0
    assert ops.layer.new_bone() == {'FINISHED'}
    rig = L.active
    rig.name = "Rig"
    ops.armature.bone_add(name="slider", head_x="0", head_y="3", tail_x="0", tail_y="4", parent="")
    ops.layer.new()
    face = L.active
    face.add_curve([(0.0, 0.0), (1.0, 0.0), (1.0, 1.0)])
    assert ops.layer.move_to_group(group=str(rig.id)) == {'FINISHED'}
    rig_id, face_id = rig.id, face.id
    L.active = rig_now()
    rig_now().select_bone("slider")


def rig_now():
    return next(l for l in L.all() if l.id == rig_id)


def face_now():
    return next(l for l in L.all() if l.id == face_id)


def bone(name="slider"):
    return next(b for b in rig_now().bones if b["name"] == name)


def actions():
    return [a["name"] for a in rig_now().actions]


def mainline():
    assert ops.anim.action_set(name="", layer=str(rig_id)) == {'FINISHED'}
    doc.frame_current = 0
    L.active = rig_now()
    rig_now().select_bone("slider")


def key_face(frame, **values):
    """In the open action: the drawing moved on `frame` (keyed)."""
    doc.frame_current = frame
    f = face_now()
    for k, v in values.items():
        setattr(f, k, v)
    doc.frame_current = 0


def posed(frame=5, **bone_values):
    """The bone posed on the mainline on `frame`, then the frame left and reached again: the drawing as it shows."""
    doc.frame_current = frame
    rig_now().bone_set("slider", **bone_values)
    doc.frame_current = frame + 1
    doc.frame_current = frame
    return face_now()


def close(a, b, eps=1e-2):
    return abs(a - b) < eps


# --- Slide X: a new Forward action keys the bone half its length along on frame 10, and plays as it slides ------------
scene()
assert bone()["drive_rows"] == ["TURN"], bone()["drive_rows"]
assert ops.armature.bone_drive_action_new(drive="SLIDE_X", side="0") == {'FINISHED'}
assert doc.action == "slider Forward" and doc.frame_current == 10, (doc.action, doc.frame_current)
k = [(k["frame"], tuple(k["value"])) for k in rig_now().keyframes('bones["slider"].position')]
assert [f for f, _ in k] == [0, 10] and close(k[-1][1][0], 0.5, 1e-5) and close(k[-1][1][1], 0.0, 1e-5), k
key_face(10, location_x=2.0)
mainline()
assert bone()["drive_actions"]["SLIDE_X"] == ("slider Forward", ""), bone()["drive_actions"]
assert "SLIDE_X" in bone()["drive_rows"]
assert bone()["turn_actions"] == ("", ""), "a slide's action is no turn's"
# Slid a quarter up the page (along its X): halfway through.
assert close(posed(position=(0.0, 3.25)).location_x, 1.0), face_now().location_x
# Its own keys there pick the frame and don't move it again.
assert close(bone()["position"][1], 3.25, 1e-4), bone()["position"]
# Sliding back, nothing plays (Back has no action); across, nothing either.
assert close(posed(frame=7, position=(0.0, 2.75)).location_x, 0.0), face_now().location_x
assert close(posed(frame=9, position=(-0.3, 3.0)).location_x, 0.0), face_now().location_x
assert ops.armature.bone_drive_action_new(drive="SLIDE_X", side="0") == {'CANCELLED'}, "that side is taken"

# --- Slide Y: across the bone, Left to its left (here left on the page); Right the other way -------------------------
scene()
assert ops.armature.bone_drive_action_new(drive="SLIDE_Y", side="0") == {'FINISHED'} and doc.action == "slider Left"
key_face(10, location_x=2.0)
mainline()
assert ops.armature.bone_drive_action_new(drive="SLIDE_Y", side="1") == {'FINISHED'} and doc.action == "slider Right"
key_face(10, location_y=2.0)
mainline()
assert bone()["drive_actions"]["SLIDE_Y"] == ("slider Left", "slider Right")
f = posed(position=(-0.125, 3.0))
assert close(f.location_x, 1.0) and close(f.location_y, 0.0), (f.location_x, f.location_y)
f = posed(frame=7, position=(0.125, 3.0))
assert close(f.location_x, 0.0) and close(f.location_y, 1.0), (f.location_x, f.location_y)
# Along the bone, neither plays.
f = posed(frame=9, position=(0.0, 3.4))
assert close(f.location_x, 0.0) and close(f.location_y, 0.0), (f.location_x, f.location_y)
# Slide Y doesn't loop.
assert ops.armature.bone_drive_loop(drive="SLIDE_Y", mode="LOOP") == {'CANCELLED'}

# --- Slide Y's Mirror: Right made from Left, the bone sliding the other way across in it ------------------------------
scene()
assert ops.armature.bone_drive_action_new(drive="SLIDE_Y", side="0") == {'FINISHED'}
key_face(10, location_x=2.0)
assert ops.armature.bone_drive_mirror(side="1") == {'CANCELLED'}, "only on the mainline"
mainline()
assert ops.armature.bone_drive_mirror(side="0") == {'CANCELLED'}, "Left isn't empty"
assert ops.armature.bone_drive_mirror(side="1") == {'FINISHED'}
assert bone()["drive_actions"]["SLIDE_Y"] == ("slider Left", "slider Right"), bone()["drive_actions"]
assert ops.anim.action_set(name="slider Right", layer=str(rig_id)) == {'FINISHED'}
k = [(k["frame"], tuple(k["value"])) for k in rig_now().keyframes('bones["slider"].position')]
assert k[-1][0] == 10 and close(k[-1][1][0], 0.0, 1e-5) and close(k[-1][1][1], -0.25, 1e-5), k
mainline()
left_x = posed(position=(-0.125, 3.0)).location_x
right_x = posed(frame=7, position=(0.125, 3.0)).location_x
assert close(left_x, 1.0) and close(abs(right_x), 1.0), ("each side plays halfway", left_x, right_x)
assert ops.armature.bone_drive_mirror(side="1") == {'CANCELLED'}, "Right isn't empty now"

# --- Size: Grow and Shrink, by the bone's scale -----------------------------------------------------------------------
scene()
assert ops.armature.bone_drive_action_new(drive="SIZE", side="0") == {'FINISHED'} and doc.action == "slider Grow"
k = [(k["frame"], tuple(k["value"])) for k in rig_now().keyframes('bones["slider"].scale')]
assert k[-1][0] == 10 and close(k[-1][1][0], 1.5, 1e-5) and close(k[-1][1][1], 1.5, 1e-5), k
key_face(10, location_x=2.0)
mainline()
assert ops.armature.bone_drive_action_new(drive="SIZE", side="1") == {'FINISHED'} and doc.action == "slider Shrink"
key_face(10, location_y=2.0)
mainline()
f = posed(scale=1.25)
assert close(f.location_x, 1.0) and close(f.location_y, 0.0), (f.location_x, f.location_y)
assert close(bone()["scale"][0], 1.25, 1e-4), ("its own size keys don't size it again", bone()["scale"])
f = posed(frame=7, scale=0.75)
assert close(f.location_x, 0.0) and close(f.location_y, 1.0), (f.location_x, f.location_y)

# --- Slide X Looping: one action once every Repeat Every, either way; only with one action ---------------------------
scene()
assert ops.armature.bone_drive_action_new(drive="SLIDE_X", side="0") == {'FINISHED'}
mainline()
assert ops.armature.bone_drive_action_new(drive="SLIDE_X", side="1") == {'FINISHED'}
mainline()
assert ops.armature.bone_drive_loop(drive="SLIDE_X", mode="LOOP") == {'CANCELLED'}, "both sides have one"
assert ops.armature.bone_drive_action(drive="SLIDE_X", side="1", action="") == {'FINISHED'}
assert "slider Back" in actions() and bone()["drive_actions"]["SLIDE_X"] == ("slider Forward", ""), "let go, it stays"
assert ops.armature.bone_drive_action(drive="SLIDE_X", side="0", action="") == {'FINISHED'}
assert ops.armature.bone_drive_loop(drive="SLIDE_X", mode="LOOP") == {'FINISHED'} and bone()["slide_loop"]
assert ops.armature.bone_slide_repeat(value="2.0") == {'FINISHED'} and close(bone()["slide_repeat"], 2.0, 1e-6)
assert ops.armature.bone_slide_repeat(value="0") == {'CANCELLED'}
assert ops.armature.bone_slide_repeat(value="nan") == {'CANCELLED'}
# A walk: the drawing goes 0 to 4 over frames 0 to 8, the bone not keyed in it.
assert ops.armature.bone_drive_action_new(drive="SLIDE_X", side="0") == {'FINISHED'}
assert doc.action == "slider Forward.001", ("a new name, the let-go one stays", doc.action)
walk = doc.action
assert rig_now().keyframes('bones["slider"].position') == [], "a looping slide's action doesn't key the bone"
key_face(0, location_x=0.0)
key_face(8, location_x=4.0)
mainline()
assert bone()["drive_actions"]["SLIDE_X"] == (walk, "")
# Slid 0.5 of every 2.0: a quarter through, frame 2 (x 1.0); 2.5 the same; back 1.5 too (wrapped round).
for frame, along in ((5, 0.5), (7, 2.5), (9, -1.5)):
    x = posed(frame=frame, position=(0.0, 3.0 + along)).location_x
    assert close(x, 1.0), (along, x)
assert ops.armature.bone_drive_loop(drive="SLIDE_X", mode="EACH") == {'FINISHED'} and not bone()["slide_loop"]

# --- Rows: + Add and x; one holding an action stays; the file keeps rows, actions, Looping and Repeat Every ----------
scene()
assert ops.armature.bone_drive_row(drive="SIZE", show="1") == {'FINISHED'}
assert bone()["drive_rows"] == ["TURN", "SIZE"], bone()["drive_rows"]
assert ops.armature.bone_drive_row(drive="SIZE", show="1") == {'CANCELLED'}, "already shown"
assert ops.armature.bone_drive_row(drive="SIZE", show="0") == {'FINISHED'}
assert ops.armature.bone_drive_row(drive="TURN", show="0") == {'FINISHED'} and bone()["drive_rows"] == []
assert ops.armature.bone_drive_action_new(drive="SLIDE_Y", side="1") == {'FINISHED'}
mainline()
assert ops.armature.bone_drive_row(drive="SLIDE_Y", show="0") == {'CANCELLED'}, "it has an action"
assert ops.armature.bone_drive_action_new(drive="SLIDE_X", side="0") == {'FINISHED'}
mainline()
assert ops.armature.bone_drive_action(drive="SLIDE_X", side="0", action="") == {'FINISHED'}
assert ops.armature.bone_drive_loop(drive="SLIDE_X", mode="LOOP") == {'FINISHED'}
assert ops.armature.bone_drive_action(drive="SLIDE_X", side="0", action="slider Forward") == {'FINISHED'}
assert ops.armature.bone_slide_repeat(value="1.5") == {'FINISHED'}
before = bone()
p = os.path.join(tempfile.mkdtemp(), "drive.oanim")
assert ops.wm.save_as_mainfile(filepath=p) == {'FINISHED'}
assert ops.wm.open_mainfile(filepath=p) == {'FINISHED'}
doc = oanim.data.document
after = bone()
for key in ("drive_actions", "drive_rows", "slide_loop", "slide_repeat"):
    assert after[key] == before[key], (key, before[key], after[key])

# --- Renaming an action keeps its row; deleting it empties the row; Set refuses one taking the bone the other way -----
scene()
assert ops.armature.bone_drive_action_new(drive="SLIDE_Y", side="0") == {'FINISHED'}
mainline()
assert ops.anim.action_rename(layer=str(rig_id), name="slider Left", to="Lean") == {'FINISHED'}
assert bone()["drive_actions"]["SLIDE_Y"] == ("Lean", ""), bone()["drive_actions"]
assert ops.armature.bone_drive_action(drive="SLIDE_Y", side="1", action="Lean") == {'CANCELLED'}, "held already"
assert ops.armature.bone_drive_action(drive="SLIDE_Y", side="0", action="") == {'FINISHED'}
assert ops.armature.bone_drive_action(drive="SLIDE_Y", side="1", action="Lean") == {'CANCELLED'}, "it goes left"
assert ops.armature.bone_drive_action(drive="SLIDE_Y", side="0", action="Lean") == {'FINISHED'}
assert ops.anim.action_delete(layer=str(rig_id), name="Lean") == {'FINISHED'}
assert bone()["drive_actions"]["SLIDE_Y"] == ("", ""), bone()["drive_actions"]

# --- A duplicate of the bone plays none of its rows' actions ----------------------------------------------------------
scene()
assert ops.armature.bone_drive_action_new(drive="SIZE", side="0") == {'FINISHED'}
key_face(10, location_x=2.0)
mainline()
assert ops.armature.duplicate_move(move_x="1.0", move_y="0.0") == {'FINISHED'}
copy = next(b for b in rig_now().bones if b["name"] != "slider")
assert copy["drive_actions"]["SIZE"] == ("", ""), copy["drive_actions"]
assert bone()["drive_actions"]["SIZE"] == ("slider Grow", "")
# With its actions, the copy plays copies of them.
rig_now().select_bone("slider")
assert ops.armature.duplicate_move(actions="1", move_x="2.0", move_y="0.0") == {'FINISHED'}
copies = [b for b in rig_now().bones if b["drive_actions"]["SIZE"][0] not in ("", "slider Grow")]
assert len(copies) == 1 and copies[0]["drive_actions"]["SIZE"][0] in actions(), [b["drive_actions"] for b in rig_now().bones]
assert bone()["drive_actions"]["SIZE"] == ("slider Grow", "")

# --- An edited action keyed to end the other way: the status bar says how it plays now (a wind-up says nothing) -------
import math
UP = math.pi / 2  # the slider's setup angle


def warned():
    return oanim.wm.banner_report()


scene()
assert ops.armature.bone_drive_action_new(drive="SLIDE_Y", side="0") == {'FINISHED'}  # Left, opened on frame 10
mainline()
assert ops.armature.bone_turn_action_new(direction="CCW") == {'FINISHED'} and doc.action == "slider"
before = warned()[0]
doc.frame_current = 5
rig_now().bone_set("slider", angle=UP - 0.2)  # a wind-up: clockwise first, still ending counterclockwise
doc.frame_current = 6
assert warned()[0] == before, ("a wind-up is no wrong way", warned())
doc.frame_current = 10
rig_now().bone_set("slider", angle=UP - 0.3)
doc.frame_current = 11
w = warned()
assert w[0] == before + 1 and w[1] == "WARNING" and "slider now ends turned clockwise" in (w[2] + w[3]), w
mainline()
assert bone()["turn_actions"] == ("", "slider"), ("it plays turning clockwise", bone()["turn_actions"])
# A slide the same: Left keyed to end right.
assert ops.anim.action_set(name="slider Left", layer=str(rig_id)) == {'FINISHED'}
before = warned()[0]
doc.frame_current = 10
rig_now().bone_set("slider", position=(0.2, 3.0))
doc.frame_current = 11
w = warned()
assert w[0] == before + 1 and "slider Left now ends slid right" in (w[2] + w[3]), w
mainline()

# --- Editing one of a bone's actions, its others play under it as they will on the mainline -------------------------
scene()
assert ops.armature.bone_drive_action_new(drive="SLIDE_X", side="0") == {'FINISHED'}  # Forward: 0.5 along by frame 10
key_face(10, location_y=2.0)
mainline()
# Its turn moves it a quarter along as well: Forward plays halfway under it, there and then.
assert ops.armature.bone_turn_action_new(direction="CCW") == {'FINISHED'}
doc.frame_current = 10
rig_now().bone_set("slider", position=(0.0, 3.25))
key_face(10, location_x=2.0)
doc.frame_current = 10
editing_y = face_now().location_y
assert close(editing_y, 1.0), ("Forward plays under the turn being edited", editing_y)
mainline()
f = posed(angle=UP + math.pi / 2)  # turned all the way: the turn plays to its end, moving the bone along
assert close(f.location_x, 2.0) and close(f.location_y, editing_y), ("as it showed while edited", f.location_x, f.location_y)

# --- A turn moving the bone and a slide turning it: each plays once a frame, the same however the frame is reached ---
scene()
assert ops.armature.bone_turn_action_new(direction="CCW") == {'FINISHED'}
doc.frame_current = 10
rig_now().bone_set("slider", position=(0.0, 3.25))
key_face(10, location_x=2.0)
mainline()
assert ops.armature.bone_drive_action_new(drive="SLIDE_X", side="0") == {'FINISHED'}
doc.frame_current = 10
rig_now().bone_set("slider", angle=UP + 0.6)
key_face(10, location_y=2.0)
mainline()
doc.frame_current = 5
rig_now().bone_set("slider", angle=UP + math.pi / 4, position=(0.0, 3.1))
seen = []
for came_from in (0, 9, 20, 4, 6):
    doc.frame_current = came_from
    doc.frame_current = 5
    f = face_now()
    seen.append((round(f.location_x, 5), round(f.location_y, 5), tuple(round(v, 5) for v in bone()["position"]),
                 round(bone()["angle"], 5)))
assert len(set(seen)) == 1, ("the same pose from every frame", seen)
p = os.path.join(tempfile.mkdtemp(), "loop.oanim")
assert ops.wm.save_as_mainfile(filepath=p) == {'FINISHED'}
assert ops.wm.open_mainfile(filepath=p) == {'FINISHED'}
doc = oanim.data.document
doc.frame_current = 5
f = face_now()
again = (round(f.location_x, 5), round(f.location_y, 5), tuple(round(v, 5) for v in bone()["position"]),
         round(bone()["angle"], 5))
assert again == seen[0], ("save and open", seen[0], again)

print("bone drive actions: ok")
