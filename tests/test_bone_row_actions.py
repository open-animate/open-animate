"""A bone's Slide X, Slide Y and Size actions (the Bone tab's Actions): a bone sized in its setup is at rest there, and a
new Size action leaves its setup size; the same when the bone is held still at the start of its action; Symmetrize fills the
other side's rows with the actions it mirrors, and pressed again changes nothing; the Actions panel's Frame slides or sizes
the bone; Looping and back to Each Way keeps an action on the side it goes, and one made while Looping plays; names there
are none of are refused. Separate leaves a gradient whole.

Run with:  OpenAnimate --background --python tests/test_bone_row_actions.py
"""

import math

import oanim

ops, L, doc, A = oanim.ops, oanim.data.layers, oanim.data.document, oanim.ops.armature
UP = math.pi / 2
FIN, NO = {'FINISHED'}, {'CANCELLED'}


def scene(bone_name="slider"):
    """A bone pointing up from (0, 3), 1 long, and a drawing beside it whose X shows what plays."""
    global rid, fid, name
    name = bone_name
    ops.wm.read_homefile(confirmed="1")
    doc.auto_key = True
    doc.auto_freeze_keys = False
    doc.frame_current = 0
    ops.layer.new_bone()
    rid = L.active.id
    A.bone_add(name=name, head_x="0", head_y="3", tail_x="0", tail_y="4", parent="")
    ops.layer.new()
    L.active.add_curve([(0, 0), (1, 0), (1, 1)])
    fid = L.active.id
    ops.layer.move_to_group(group=str(rid))
    pick()


def rig():
    return next(l for l in L.all() if l.id == rid)


def face():
    return next(l for l in L.all() if l.id == fid)


def bone(which=None):
    return next(b for b in rig().bones if b["name"] == (which or name))


def pick():
    L.active = rig()
    rig().select_bone(name)


def mainline():
    ops.anim.action_set(name="", layer=str(rid))
    doc.frame_current = 0
    pick()


def key_face(frame, x):
    doc.frame_current = frame
    face().location_x = x
    doc.frame_current = 0


def shown(frame):
    doc.frame_current = frame
    return face().location_x


def posed(frame, **values):
    doc.frame_current = frame
    rig().bone_set(name, **values)
    doc.frame_current = frame + 1
    return shown(frame)


def sized_setup(size):
    rig().bone_set(name, scale=size)
    doc.frame_current = 1
    doc.frame_current = 0
    pick()


def rows(which):
    return bone(which)["drive_actions"]


def near(a, b, tol=1e-2):
    return abs(a - b) < tol


# --- A new Size action leaves the bone's setup size, and grows from it.
scene()
sized_setup(2.0)
assert A.bone_drive_action_new(drive="SIZE", side="0") == FIN
key_face(10, 2.0)
mainline()
assert bone()["scale"] == (2.0, 2.0), ("setup scale was 2, now", bone()["scale"])
x = shown(3)
assert near(x, 0.0), ("at rest the drawing should be at 0, is at", x)
half, full = posed(5, scale=2.5), posed(9, scale=3.0)
assert near(half, 1.0) and near(full, 2.0), ("half grown and grown", half, full)
print("new size action on a sized bone: OK")

# --- An action set on a sized bone's row grows from its setup size too.
scene()
sized_setup(2.0)
assert ops.anim.action_new(name="Puff", layer=str(rid)) == FIN
key_face(10, 2.0)
mainline()
assert A.bone_drive_action(drive="SIZE", side="1", action="Puff") == FIN
assert bone()["scale"] == (2.0, 2.0), bone()["scale"]
rest, shrunk = shown(3), posed(5, scale=1.0)
assert near(rest, 0.0) and near(shrunk, 2.0), ("at rest and shrunk to half", rest, shrunk)
print("action set on a sized bone: OK")

# --- A bone sized after its Size action was made is at rest at its new size.
scene()
A.bone_drive_action_new(drive="SIZE", side="0")
key_face(10, 2.0)
mainline()
sized_setup(2.0)
x = shown(3)
assert near(x, 0.0), ("at rest the drawing should be at 0, is at", x)
print("sized setup at rest: OK")

# --- A flipped bone is at rest, not shrunk.
scene()
A.bone_drive_action_new(drive="SIZE", side="1")
key_face(10, 2.0)
mainline()
rig().bone_set(name, scale=(-1.0, 1.0))
doc.frame_current = 1
doc.frame_current = 0
x = shown(3)
assert near(x, 0.0), ("a flipped bone at rest shows the drawing at", x)
# An action made on the flipped bone plays to its end as the bone shrinks, flipped still.
scene()
sized_setup((-1.0, 1.0))
A.bone_drive_action_new(drive="SIZE", side="1")
key_face(10, 2.0)
mainline()
x = posed(20, scale=(-0.5, 0.5))
assert near(x, 2.0), ("a flipped bone shrunk to half shows the drawing at", x)
print("flipped setup at rest: OK")

# --- A bone held still at the start of its action plays nothing at rest: a slide, then a turn.
for turn in (False, True):
    scene()
    (A.bone_turn_action_new(direction="CCW") if turn else A.bone_drive_action_new(drive="SLIDE_X", side="0"))
    doc.frame_current = 5
    rig().bone_set(name, position=(0, 3.0), angle=UP)
    rig().keyframe_insert(f'bones["{name}"].' + ("angle" if turn else "position"), 5)
    key_face(5, 1.0)
    key_face(10, 2.0)
    mainline()
    x = shown(3)
    assert near(x, 0.0), ("a turn" if turn else "a slide", "held to frame 5: at rest the drawing is at", x)
    moved = posed(8, angle=UP + UP) if turn else posed(8, position=(0, 3.5))
    assert near(moved, 2.0), ("gone all the way", moved)
print("held start: OK")

# --- Symmetrize fills the other side's rows with the actions it mirrors (Slide Y's Left and Right swapped), and
# pressed again, with or without them, changes nothing there.
scene("jaw_L")
for drive in ("SLIDE_X", "SLIDE_Y", "SIZE"):
    assert A.bone_drive_action_new(drive=drive, side="0") == FIN
    key_face(10, 1.0)
    mainline()
assert A.symmetrize() == FIN
want = {"SLIDE_X": ("jaw_R Forward", ""), "SLIDE_Y": ("", "jaw_R Right"), "SIZE": ("jaw_R Grow", "")}
assert rows("jaw_R") == want, rows("jaw_R")
for _ in range(3):
    pick()
    A.symmetrize(action_bone_actions="0")
    assert rows("jaw_R") == want, ("pressed again, the actions left alone", rows("jaw_R"))
pick()
A.symmetrize(positions="0")
assert rows("jaw_R") == want, ("pressed again, the bones left alone", rows("jaw_R"))
assert rows("jaw_L")["SLIDE_X"] == ("jaw_L Forward", "")
print("symmetrize fills rows: OK")

# --- With the actions left alone, a row the other side has no action for keeps its own.
scene("jaw_L")
A.bone_add(name="jaw_R", head_x="2", head_y="3", tail_x="2", tail_y="4", parent="")
pick()
A.bone_drive_action_new(drive="SLIDE_X", side="0")
mainline()
rig().select_bone("jaw_R")
name = "jaw_R"
pick()
assert ops.anim.action_new(name="Wag", layer=str(rid)) == FIN
mainline()
assert A.bone_drive_action(drive="SLIDE_X", side="0", action="Wag") == FIN
name = "jaw_L"
pick()
A.symmetrize(action_bone_actions="0")
assert rows("jaw_R")["SLIDE_X"] == ("Wag", ""), rows("jaw_R")["SLIDE_X"]
print("symmetrize keeps a row of its own: OK")

# --- An action the other side holds in another row goes to the row it has here.
scene("jaw_L")
A.bone_drive_action_new(drive="SIZE", side="0")
mainline()
assert A.symmetrize() == FIN
name = "jaw_R"
pick()
assert A.bone_drive_action(drive="SIZE", side="0", action="") == FIN
assert A.bone_drive_action(drive="SLIDE_X", side="1", action="jaw_R Grow") == FIN
name = "jaw_L"
pick()
A.symmetrize(action_bone_actions="0")
assert rows("jaw_R")["SIZE"] == ("jaw_R Grow", "") and rows("jaw_R")["SLIDE_X"] == ("", ""), rows("jaw_R")
print("symmetrize puts an action in its row: OK")

# --- The Actions panel's Frame slides or sizes the bone to where the action is on that frame, never turning it.
scene()
A.bone_drive_action_new(drive="SLIDE_X", side="0")
doc.frame_current = 10
rig().bone_set(name, angle=UP + 0.5)
key_face(10, 2.0)
mainline()
doc.frame_current = 5
assert ops.anim.action_play_set(name="slider Forward", layer=str(rid), frame="5") == FIN
at, turned, x = bone()["position"], bone()["angle"] - UP, face().location_x
assert near(at[1], 3.25, 1e-3) and near(x, 1.0), ("Frame 5 of 10: the bone is at", at, "the drawing at", x)
# Moved sideways first, it stays there.
rig().bone_set(name, position=(0.4, 3.0))
assert ops.anim.action_play_set(name="slider Forward", layer=str(rid), frame="5") == FIN
at = bone()["position"]
assert near(at[0], 0.4, 1e-3) and near(at[1], 3.25, 1e-3), ("slid from beside its setup place, the bone is at", at)
scene()
A.bone_drive_action_new(drive="SIZE", side="0")
key_face(10, 2.0)
mainline()
doc.frame_current = 5
assert ops.anim.action_play_set(name="slider Grow", layer=str(rid), frame="5") == FIN
assert near(bone()["scale"][0], 1.25, 1e-3) and near(face().location_x, 1.0), (bone()["scale"], face().location_x)
print("panel frame: OK")

# --- And a Looping Slide X's, its frames sharing one Repeat Every.
scene()
A.bone_drive_loop(drive="SLIDE_X", mode="LOOP")
A.bone_slide_repeat(value="2")
A.bone_drive_action_new(drive="SLIDE_X", side="0")
key_face(8, 4.0)
mainline()
doc.frame_current = 5
assert ops.anim.action_play_set(name="slider Forward", layer=str(rid), frame="2") == FIN
assert near(bone()["position"][1], 3.5, 1e-3) and near(face().location_x, 1.0), (bone()["position"], face().location_x)
print("looping panel frame: OK")

# --- A Back action made Looping and set to Each Way again is still the Back one.
scene()
A.bone_drive_action_new(drive="SLIDE_X", side="1")
key_face(10, 2.0)
mainline()
assert A.bone_drive_loop(drive="SLIDE_X", mode="LOOP") == FIN and A.bone_drive_loop(drive="SLIDE_X", mode="EACH") == FIN
assert bone()["drive_actions"]["SLIDE_X"] == ("", "slider Back"), bone()["drive_actions"]["SLIDE_X"]
assert near(posed(5, position=(0, 2.75)), 1.0)
print("back action after looping: OK")

# --- An action made while Looping plays once it is Each Way: as far as a new Forward action goes.
scene()
A.bone_drive_loop(drive="SLIDE_X", mode="LOOP")
A.bone_drive_action_new(drive="SLIDE_X", side="0")
key_face(8, 4.0)
mainline()
assert A.bone_drive_loop(drive="SLIDE_X", mode="EACH") == FIN
got = [posed(f, position=(0, 3 + v)) for f, v in ((5, 0.25), (9, 0.5), (13, 3.0))]
assert near(got[0], 2.0) and near(got[1], 4.0) and near(got[2], 4.0), ("slid .25, .5 and 3 along", got)
print("looping action set to each way: OK")

# --- A drive, side, direction or mode there is none of is refused, nothing changed.
scene()
for op, args in ((A.bone_drive_loop, {"drive": "BOGUS", "mode": "LOOP"}), (A.bone_drive_row, {"drive": "BOGUS", "show": "0"}),
                 (A.bone_drive_action_new, {"drive": "BOGUS"}), (A.bone_drive_action_new, {"drive": "SLIDE_X", "side": "7"}),
                 (A.bone_drive_action_new, {"drive": "SLIDE_X", "side": "left"}),
                 (A.bone_turn_action_new, {"direction": "UP"}), (A.bone_turns, {"mode": "BOGUS"})):
    assert op(**args) == NO, args
assert not rig().actions, rig().actions
assert A.bone_turns(mode="FULL") == FIN
assert A.bone_turns(mode="BOGUS") == NO and bone()["full_turn"]
print("unknown names: OK")

# --- Separate leaves a gradient alone: its points are its stops.
ops.wm.read_homefile(confirmed="1")
ops.layer.new_gradient(x1="-1", y1="0", x2="1", y2="0")
n = len(L.all())
L.active.select_points([0, 1])
assert ops.mesh.separate() == NO
assert len(L.all()) == n, [l.name for l in L.all()]
print("separate on a gradient: OK")
