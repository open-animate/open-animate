"""Symmetrize mirrors every fix that follows a bone: a knob's two fixes each have one of their own on the other side, and run again each
replaces that one, leaving what the other side has besides.

Run with:  OpenAnimate --background --python tests/test_symmetrize_two_fixes.py
"""
import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
A, M = ops.armature, ops.anim
FIN = {"FINISHED"}


def body():
    return next(l for l in layers.all() if l.name == "Body")


def bone(name):
    return next(b for b in body().bones if b["name"] == name)


def turned(name, by):
    body().bone_set(name, angle=bone(name)["setup_angle"] + by)


def pick(name):
    layers.active = body()
    A.select_none()
    body().select_bone(name)


def mainline(frame=0):
    M.action_set(name="")
    doc.frame_current = frame


def fix_new(knob, end, arm, by):
    """A fix along `knob`'s way from its middle to `end`, where `arm` is turned by `by`."""
    mainline(5)
    body().bone_set(knob, knob=(0, 0))
    pick(knob)
    assert A.bone_fix_new() == FIN
    doc.frame_current = 25
    body().bone_set(knob, knob=end)
    turned(arm, by)
    doc.frame_current = 24
    doc.frame_current = 25
    mainline(5)
    body().bone_set(knob, knob=(0, 0))
    mainline()
    # (Named for where it ends once it is left.)
    return fixes(knob)[-1]


def fixes(knob):
    return [f["name"] for f in body().bone_fixes if f["follows"] == [knob]]


def shown(knob, at, arm):
    doc.frame_current = 5
    for name in ("Dial_L", "Dial_R"):
        body().bone_set(name, knob=at if name == knob else (0, 0))
    doc.frame_current = 6
    doc.frame_current = 5
    return bone(arm)["angle"] - bone(arm)["setup_angle"]


def symmetrized():
    pick("Dial_L")
    assert A.symmetrize(action_bone_actions="1") == FIN


def mirrored(right, up):
    for at, by in (((24, 0), right), ((0, 24), up)):
        left, other = shown("Dial_L", at, "Arm_L"), shown("Dial_R", (-at[0], at[1]), "Arm_R")
        assert abs(left - by) < 2e-3 and abs(other + by) < 2e-3, (at, by, left, other)


def scene():
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.frame_end = 40
    doc.auto_key, doc.auto_freeze_keys = True, False
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Body"
    for name, head, tail, parent in (("Spine", (0, 0), (0, 1), ""), ("Arm_L", (.2, 1), (.8, .9), "Spine"),
                                     ("Arm_R", (-.2, 1), (-.8, .9), "Spine"), ("Dial_L", (3, 3), (3.5, 3), "")):
        A.select_none()
        assert A.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]), tail_y=repr(tail[1]),
                          parent=parent) == FIN
    for name, by in (("Dial_L Right", .3), ("Dial_L Up", -.3), ("Dial_L Down", .1)):
        assert M.action_new(name=name) == FIN
        doc.frame_current = 24
        turned("Arm_L", by)
        mainline()
    pick("Dial_L")
    assert A.bone_convert(type="CONTROLLER_2D") == FIN
    assert A.controller_side(side="RIGHT", action="Dial_L Right") == FIN
    assert A.controller_side(side="UP", action="Dial_L Up") == FIN
    assert A.controller_side(side="DOWN", action="Dial_L Down") == FIN


scene()
right = fix_new("Dial_L", (24, 0), "Arm_L", .8)
up = fix_new("Dial_L", (0, 24), "Arm_L", -.9)
symmetrized()
made = fixes("Dial_R")
assert len(made) == 2 and "Left" in made[0] and "Up" in made[1], made
mirrored(.8, -.9)

# --- Run again after one was changed: each replaces its own ---------------------------------------------------------------
mainline()
assert M.action_set(name=right) == FIN
doc.frame_current = 25
turned("Arm_L", .5)
mainline()
symmetrized()
assert fixes("Dial_R") == made, (made, fixes("Dial_R"))
mirrored(.5, -.9)

# --- In another order there, each still goes over its own -------------------------------------------------------------------
mainline()
assert M.action_delete(name=made[0]) == FIN
symmetrized()
swapped = fixes("Dial_R")
assert len(swapped) == 2 and "Up" in swapped[0] and "Left" in swapped[1], swapped
symmetrized()
assert fixes("Dial_R") == swapped, (swapped, fixes("Dial_R"))
mirrored(.5, -.9)
made = swapped

# --- One the other side has besides stays --------------------------------------------------------------------------------
extra = fix_new("Dial_R", (0, -24), "Arm_R", .35)
symmetrized()
assert fixes("Dial_R") == made + [extra], (made, extra, fixes("Dial_R"))
mirrored(.5, -.9)
assert abs(shown("Dial_R", (0, -24), "Arm_R") - .35) < 2e-3

# --- One taken along another way since goes over its own all the same ----------------------------------------------------
mainline()
assert M.action_delete(name=extra) == FIN
assert M.action_set(name=up) == FIN
doc.frame_current = 25
body().bone_set("Dial_L", knob=(0, -24))
mainline()
symmetrized()
assert len(fixes("Dial_R")) == 2, fixes("Dial_R")
left, other = shown("Dial_L", (0, -24), "Arm_L"), shown("Dial_R", (0, -24), "Arm_R")
assert left < -.4 and abs(left + other) < 2e-3, (left, other)
print("ok")
