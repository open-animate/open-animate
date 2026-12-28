"""Keep Animation in rigs with a fix action: a fix plays on top of the other actions, so its keys are put right after theirs,
and what follows a bone goes along when the bone hangs from its parent another way."""
import math

import oanim

ops, layers, doc, wm = oanim.ops, oanim.data.layers, oanim.data.document, oanim.wm
DONE = {"FINISHED"}


def named(name):
    return next(l for l in layers.all() if l.name == name)


def rig(*bones):
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.auto_key = True
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Rig"
    for name, x, parent in bones:
        assert ops.armature.bone_add(name=name, head_x=str(x), head_y="0", tail_x=str(x + 1), tail_y="0", parent=parent) == DONE
        ops.armature.select_none()


def inside(name, group):
    if named(name).parent is None or named(name).parent.name != group:
        layers.active = named(name)
        assert ops.layer.move_to_group(group=str(named(group).id)) == DONE


def drawing(points, group):
    assert ops.layer.new() == DONE
    layers.active.name = "Art"
    layers.active.add_curve(points, closed=True, fill=True)
    inside("Art", group)


def leave():
    """Out of the action being edited, back to frame 0."""
    doc.frame_current = 9
    assert ops.anim.action_set(name="") == DONE
    doc.frame_current = 0


def shown(frames):
    out = {}
    for f in frames:
        doc.frame_current = f
        out[f] = [tuple(p[:2]) for p in named("Art").shown()[0]]
    doc.frame_current = 0
    return out


def same(was, now, what):
    off = {f: round(max(math.dist(a, b) for a, b in zip(was[f], now[f])), 4) for f in was}
    assert max(off.values()) < 2e-3, (what, off)


# --- Apply Selected as Rest Pose, a drawing's points following a bone the fix moves ----------------------------------------
rig(("Base", -1, ""), ("Up", 0, "Base"), ("Lo", 1, "Up"), ("Side", 6, ""))
drawing([(1.2, 0.1), (1.8, 0.1), (1.8, 0.5)], "Rig")
layers.active = named("Art")
assert ops.layer.parent_bone_set(bone="Lo", deform="POINTS") == DONE
for f, turns in ((6, (0.4, -0.7, 0.9, 0.5)), (12, (-0.6, 1.0, 0.3, -0.8))):
    doc.frame_current = f
    for bone, turn in zip(("Base", "Up", "Lo", "Side"), turns):
        named("Rig").bone_set(bone, angle=turn)
layers.active = named("Rig")
ops.armature.select_none()
assert ops.armature.bone_fix_new(bones="Up,Side") == DONE
doc.frame_current = 1
named("Rig").bone_set("Lo", angle=-0.9)
named("Rig").bone_set("Base", angle=0.7)
leave()
was = shown((6, 12))
doc.frame_current = 12
assert named("Rig").bone_fixes[0]["strength"] > 0.99
layers.active = named("Rig")
ops.armature.select_none()
named("Rig").select_bone("Up")
assert ops.armature.apply_selected_as_rest() == DONE
same(was, shown((6, 12)), "a new rest pose moved the drawing")
assert "stops playing" not in oanim.wm.banner_report()[3], "Side still goes along its line"

# The pose a fix is made for made the rest: its bones are at rest all along its line then, so it never plays, and the status bar says
# so. The pose of another frame leaves it playing.
for frame, stops in ((12, True), (6, False)):
    rig(("Up", 0, ""), ("Lo", 1, "Up"), ("Side", 6, ""))
    for f, turn in ((6, 0.4), (12, -0.6)):
        doc.frame_current = f
        named("Rig").bone_set("Up", angle=turn)
        named("Rig").bone_set("Side", angle=turn * 2)
    layers.active = named("Rig")
    ops.armature.select_none()
    assert ops.armature.bone_fix_new(bones="Up,Side") == DONE
    name = named("Rig").bone_fixes[0]["name"]
    doc.frame_current = 1
    named("Rig").bone_set("Lo", angle=-0.9)
    leave()
    doc.frame_current = frame
    layers.active = named("Rig")
    ops.armature.select_none()
    last = oanim.wm.banner_report()
    assert ops.armature.apply_pose_as_rest() == DONE
    said = oanim.wm.banner_report()[3] if oanim.wm.banner_report() != last else ""
    assert ("The fix " + name + " stops playing" in said) == stops, (frame, said)
    doc.frame_current = 12
    assert (named("Rig").bone_fixes[0]["strength"] < 0.01) or not stops, (frame, named("Rig").bone_fixes)

# --- A group let go of its bone, the fix following a knob --------------------------------------------------------------------
rig(("A", 0, ""), ("B", 2, ""), ("K", 4, ""))
assert ops.layer.new_group() == DONE
layers.active.name = "Group"
inside("Group", "Rig")
layers.active = named("Group")
drawing([(0, 0.5), (1, 0.5), (1, 1)], "Group")
layers.active = named("Group")
assert ops.layer.parent_bone_set(bone="A", deform="LAYER") == DONE
layers.active = named("Rig")
ops.armature.select_none()
named("Rig").select_bone("K")
assert ops.armature.bone_convert(type="CONTROLLER_2D") == DONE
for side, turn in (("RIGHT", 0.6), ("UP", -0.5)):
    layers.active = named("Rig")
    ops.armature.select_none()
    named("Rig").select_bone("K")
    assert ops.armature.controller_action_new(side=side) == DONE
    doc.frame_current = 10
    named("Rig").bone_set("A", angle=turn)
    leave()
for f, turn, knob in ((6, 0.5, (4, 7)), (12, -0.4, None), (14, None, (-3, 5))):
    doc.frame_current = f
    if turn is not None:
        named("Rig").bone_set("A", angle=turn)
    if knob is not None:
        named("Rig").bone_set("K", knob=knob)
doc.frame_current = 6
layers.active = named("Rig")
ops.armature.select_none()
assert ops.armature.bone_fix_new(bones="K") == DONE
doc.frame_current = 10
named("Rig").bone_set("K", knob=(8, 1))
named("Rig").bone_set("B", angle=1.1)
leave()
frames = (0, 6, 12, 14, 20)
was = shown(frames)
layers.active = named("Group")
assert ops.layer.parent_bone_set(bone="", keep_animation="1") == DONE
same(was, shown(frames), "a group let go of moved its drawing")

# --- The order the actions are put right in: a knob's made after the fix, and one that plays nowhere, where the fix shows ------
rig(("A", 0, ""), ("B", 2, ""), ("K", 4, ""))
drawing([(0, 0.5), (1, 0.5), (1, 1)], "Rig")
layers.active = named("Art")
assert ops.layer.parent_bone_set(bone="A", deform="POINTS") == DONE
layers.active = named("Rig")
ops.armature.select_none()
named("Rig").select_bone("K")
assert ops.armature.bone_convert(type="CONTROLLER_2D") == DONE


def side_action(side, turn):
    layers.active = named("Rig")
    ops.armature.select_none()
    named("Rig").select_bone("K")
    assert ops.armature.controller_action_new(side=side) == DONE
    doc.frame_current = 10
    named("Rig").bone_set("A", angle=turn)
    leave()


side_action("UP", 0.2)
doc.frame_current = 6
named("Rig").bone_set("B", angle=0.8)
named("Rig").bone_set("K", knob=(6, 5))
layers.active = named("Rig")
ops.armature.select_none()
assert ops.armature.bone_fix_new(bones="B,K") == DONE
fix = named("Rig").bone_fixes[0]["name"]
doc.frame_current = 1
named("Rig").bone_set("A", angle=0.9)
leave()
side_action("RIGHT", 0.6)
layers.active = named("Rig")
assert ops.anim.action_new(name="Act") == DONE
doc.frame_current = 8
named("Rig").bone_set("B", angle=0.8)
named("Rig").bone_set("K", knob=(6, 5))
leave()


def in_action(name, frames):
    layers.active = named("Rig")
    assert ops.anim.action_set(name=name) == DONE
    out = shown(frames)
    leave()
    return out


was = [shown((0, 6, 12)), in_action("Act", (8,)), in_action(fix, (1,))]
assert math.dist(was[1][8][1], was[0][0][1]) > 0.3, "the fix shows in the action"
layers.active = named("Art")
assert ops.layer.parent_bone_set(bone="", keep_animation="1") == DONE
now = [shown((0, 6, 12)), in_action("Act", (8,)), in_action(fix, (1,))]
for a, b, what in zip(was, now, ("the mainline", "an action the fix shows in", "the fix's own")):
    same(a, b, "a drawing let go of moved in " + what)

# --- Inherit Rotation turned off on a bone the fix follows: it still plays on the frame it was made on ------------------------
rig(("Base", -1, ""), ("Up", 0, "Base"), ("Lo", 1, "Up"), ("Side", 7, ""), ("Prop", 4, ""))
for f, a, b in ((6, 0.4, 0.2), (12, 0.9, 0.7)):
    doc.frame_current = f
    for bone, turn in (("Base", a * 0.8), ("Up", a), ("Lo", b), ("Side", b)):
        named("Rig").bone_set(bone, angle=turn)
layers.active = named("Rig")
ops.armature.select_none()
assert ops.armature.bone_fix_new(bones="Lo,Side") == DONE
doc.frame_current = 1
named("Rig").bone_set("Prop", angle=1.0)
named("Rig").bone_set("Up", angle=1.6)
leave()


def tails():
    doc.frame_current = 12
    out = [next(b for b in named("Rig").bones if b["name"] == n)["tail"] for n in ("Up", "Lo", "Prop")]
    doc.frame_current = 0
    return out


was = tails()
layers.active = named("Rig")
assert ops.armature.bone_relations_set(bone="Lo", keep_animation="1", inherit_rotation="0") == DONE
said = wm.banner_report()[3]
assert "blends in by the bone's new turn" in said, said
now = tails()
off = [round(math.dist(a[:2], b[:2]), 4) for a, b in zip(was, now)]
assert max(off) < 2e-3, ("the fix no longer plays where it was made", off)
doc.frame_current = 12
assert named("Rig").bone_fixes[0]["strength"] > 0.99

# --- A fix that plays in part on frame 0, where nothing is keyed: what is let hang from a bone it turns stays there too -----------
def turned_by_fix():
    rig(("Arm", -1, ""), ("K1", 3, ""), ("K2", 5, ""))
    doc.auto_freeze_keys = False
    drawing([(1, 0), (1.3, 0), (1.3, 0.3), (1, 0.3)], "Rig")
    doc.frame_current = 12
    named("Rig").bone_set("K1", angle=0.12)
    named("Rig").bone_set("K2", angle=-0.1)
    layers.active = named("Rig")
    ops.armature.select_none()
    assert ops.armature.bone_fix_new(bones="K1,K2") == DONE
    doc.frame_current = 10
    named("Rig").bone_set("K1", angle=1.1)
    named("Rig").bone_set("K2", angle=-0.7)
    doc.frame_current = 1
    named("Rig").bone_set("Arm", angle=1.8)
    leave()
    doc.frame_current = 20
    for bone, turn in (("Arm", 0.3), ("K1", 0.0), ("K2", 0.0)):
        named("Rig").bone_set(bone, angle=turn)
    doc.frame_current = 0


def first_frame():
    """Frame 0 as it plays."""
    doc.frame_current = 0
    wm.set_edit_mode("POSE")
    out = [tuple(p[:2]) for p in named("Art").shown()[0]], next(b for b in named("Rig").bones if b["name"] == "Arm")["angle"]
    wm.set_edit_mode("EDIT")
    return out


for how in ("hung from it", "weighted to it"):
    turned_by_fix()
    was = first_frame()
    assert abs(was[1]) > 0.3, ("the fix turns the arm on the first frame", was[1])
    layers.active = named("Art")
    if how == "hung from it":
        assert ops.layer.parent_bone_set(bone="Arm", deform="LAYER", keep_animation="1") == DONE
    else:
        named("Rig").select_bone("Arm")
        ops.mesh.select_all()
        assert ops.weight.assign(weight="1", keep_animation="1") == DONE
    now = first_frame()
    off = max(math.dist(p, q) for p, q in zip(was[0], now[0]))
    assert off < 2e-3, ("the first frame jumped", how, off)

print("keep animation fixes: ok")
