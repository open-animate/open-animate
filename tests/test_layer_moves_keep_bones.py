"""Layers moved, ungrouped, converted and copied keep what moves and clips them: dragging one to another bone group in the
Layers editor binds it as Move to Group does (the bone of the same name), out and back again too; Ungroup refuses a group
that follows a bone, is clipped or has layers clipped to it; a group turned into a bone group or back never leaves what is
inside on an unrelated bone; a group copied as references keeps the clips inside it; breaking a reference of a drawing
whose Armature was taken off keeps it still; Symmetrize on a reference never makes the other side a reference to itself;
Move to Group refuses what is no group.

Run with:  OpenAnimate --background --python tests/test_layer_moves_keep_bones.py
"""

import math
import os
import tempfile

import oanim

ops, L, wm, doc = oanim.ops, oanim.data.layers, oanim.wm, oanim.data.document
FIN, NO = {'FINISHED'}, {'CANCELLED'}


def fresh():
    ops.wm.read_homefile(confirmed="1")
    doc.auto_freeze_keys = False
    doc.auto_key = True
    doc.frame_current = 0


def find(name):
    return next(l for l in L.all() if l.name == name)


def pick(*names):
    for l in L.all():
        l.select = False
    for n in names:
        find(n).select = True
    L.active = find(names[-1])


def into(name, group):
    pick(name)
    assert ops.layer.move_to_group(group=str(find(group).id)) == FIN


def rig(name, *bones):
    ops.layer.new_bone()
    L.active.name = name
    for i, b in enumerate(bones):
        assert ops.armature.bone_add(name=b, head_x="0", head_y=str(3 * i), tail_x="1", tail_y=str(3 * i), parent="") == FIN


def draw(name, group=None):
    ops.layer.new()
    L.active.name = name
    L.active.add_curve([(0.5, 0.0), (0.9, 0.0)])
    if group:
        into(name, group)
    pick(name)


def square(name, r=1.0, x=0.0):
    ops.layer.new()
    L.active.name = name
    assert L.active.add_primitive("BOX", [(x - r, -r), (x + r, r)], fill=True)


def turned(rig_name, bone, angle, frame=10):
    doc.frame_current = frame
    find(rig_name).bone_set(bone, angle=angle)
    doc.frame_current = 0


def angle(name, frame=10):
    doc.frame_current = frame
    layer = find(name)
    (ax, ay), (bx, by) = [layer.to_document(p) for p in layer.evaluated()[0][:2]]
    doc.frame_current = 0
    return math.atan2(by - ay, bx - ax)


def names():
    return ["." * depth + n for n, depth, _ in wm.layers_rows()]


def drop(name, over, share, x=150.0):
    """Drags `name` in the Layers editor to `share` of the way down the row `over`."""
    rows = [n for n, _, _ in wm.layers_rows()]
    assert wm.layers_drop(find(name), x, (rows.index(over) + share) * 22.0, True)["moved"], names()


def group_of(name, *members):
    pick(*members)
    assert ops.layer.group() == FIN
    L.active.name = name


# --- Dragged from one bone group into another: bound to the bone of the same name, as Move to Group does.
fresh()
rig("A", "head", "jaw")
rig("B", "jaw", "teeth")
find("A").expanded = find("B").expanded = True
draw("Art", "A")
assert ops.layer.parent_bone_set(bone="jaw") == FIN
pick("Art")
drop("Art", "B", 0.9)
assert names().index(".Art") == names().index("B") + 1, names()
assert find("Art").parent_bone == "jaw", ("dragged there it is bound to", find("Art").parent_bone)
print("dragged to another bone group: OK")

# --- Dragged out of every bone group and put back: bound as it was, moved back either way.
for back in (lambda: into("Art", "A"), lambda: drop("Art", "A", 0.9)):
    fresh()
    rig("A", "head", "jaw")
    find("A").expanded = True
    draw("Art", "A")
    assert ops.layer.parent_bone_set(bone="jaw") == FIN
    pick("Art")
    drop("Art", "Layer 1", 0.9, x=0.0)
    assert "Art" in names(), names()
    back()
    assert find("Art").parent_bone == "jaw", ("back in A it is bound to", find("Art").parent_bone)
print("dragged out and back: OK")

# --- Several dragged at once keep their order, dropped below a layer of their own group, above one and into a group.
for picked, over, share, want in ((("c", "a"), "d", 0.9, ["b", "d", "a", "c"]), (("d", "b"), "a", 0.1, ["b", "d", "a", "c"])):
    fresh()
    for n in ("d", "c", "b", "a"):
        square(n)
    pick(*picked)
    drop(picked[-1], over, share, x=0.0)
    assert [n for n in names() if n in "abcd"] == want, (over, share, names())
# Among the others, not at an end: one further down, one further up.
for picked, over, share, want in ((("b", "a"), "d", 0.9, ["c", "d", "a", "b", "e"]), (("e", "d"), "b", 0.1, ["a", "d", "e", "b", "c"])):
    fresh()
    for n in ("e", "d", "c", "b", "a"):
        square(n)
    pick(*picked)
    drop(picked[-1], over, share, x=0.0)
    assert [n for n in names() if n in "abcde"] == want, (over, share, names())
fresh()
for n in ("d", "c", "b", "a"):
    square(n)
ops.layer.new_group()
L.active.name = "G"
pick("c", "a")
drop("a", "G", 0.5)
assert [n for n in names() if n != "Layer 1"] == ["G", ".a", ".c", "b", "d"], names()
print("several dragged: OK")

# --- The first layer dragged into an empty switch is its drawing, as with Move to Group.
fresh()
ops.layer.new_switch()
L.active.name = "Sw"
find("Sw").expanded = True
square("art")
pick("art")
drop("art", "Sw", 0.5)
doc.frame_current = 0
assert ".art" in names(), names()
shown = find("Sw").switch_active  # its name
assert shown == "art", shown
print("dragged into an empty switch: OK")

# --- Ungroup refuses a group that follows a bone, one clipped to the layer below, and one with layers clipped to it.
fresh()
rig("Rig", "Arm")
turned("Rig", "Arm", 1.0)
draw("Art", "Rig")
group_of("Hand", "Art")
assert ops.layer.parent_bone_set(bone="Arm") == FIN
was = angle("Art")
assert abs(was - 1.0) < 1e-3, was
pick("Hand")
assert ops.layer.ungroup() == NO and abs(angle("Art") - was) < 1e-6, names()
fresh()
square("face")
square("art", 3.0)
assert ops.mask.clip_to_below(layer="art", set="1") == FIN
group_of("G", "art")
assert find("G").clip_to_below
pick("G")
assert ops.layer.ungroup() == NO and find("G").clip_to_below
fresh()
square("a")
square("b")
group_of("G", "a", "b")
square("art", 3.0)
assert ops.mask.clip_to_below(layer="art", set="1") == FIN
was = find("art").mask_summary
pick("G")
assert ops.layer.ungroup() == NO and find("art").mask_summary == was, find("art").mask_summary
assert ops.mask.clip_to_below(layer="art", set="0") == FIN
pick("G")
assert ops.layer.ungroup() == FIN, "nothing clipped to it now"
print("ungroup: OK")

# --- A group in a bone group turned into a bone group of its own: what is inside lets go of the bones around it.
fresh()
rig("Rig", "Arm")
draw("Art", "Rig")
assert ops.layer.parent_bone_set(bone="Arm") == FIN
group_of("G", "Art")
pick("G")
assert ops.layer.convert_to_bone() == FIN
assert ops.armature.bone_add(name="New", head_x="0", head_y="0", tail_x="0", tail_y="1", parent="") == FIN
assert find("Art").parent_bone == "", ("bound to", find("Art").parent_bone)
print("convert to bone group: OK")

# --- And a bone group in another turned into a plain group: bound to the bone of the same name around it, or none.
fresh()
rig("Outer", "Leg", "Foot")
rig("Inner", "Finger", "Leg")
into("Inner", "Outer")
draw("Art", "Inner")
assert ops.layer.parent_bone_set(bone="Finger") == FIN
draw("Boot", "Inner")
assert ops.layer.parent_bone_set(bone="Leg") == FIN
pick("Inner")
assert ops.layer.convert_to_group() == FIN
assert (find("Art").parent_bone, find("Boot").parent_bone) == ("", "Leg"), (find("Art").parent_bone, find("Boot").parent_bone)
print("convert to group: OK")

# --- A group copied as references keeps the clips of the layers in it, with their settings.
fresh()
square("face")
square("art", 3.0)
assert ops.mask.clip_to_below(layer="art", set="1") == FIN and ops.mask.clip_to_below(layer="art", show="0") == FIN
group_of("G", "face", "art")
pick("G")
assert ops.layer.make_reference() == FIN
arts = [l for l in L.all() if l.name == "art"]
assert len(arts) == 2 and arts[0].mask_summary == arts[1].mask_summary, [l.mask_summary for l in arts]
assert all(l.clip_to_below for l in arts)
assert not any(l.clip_show for l in arts), "its eye, closed"
print("references keep clips: OK")

# --- A reference of a drawing whose Armature was taken off, its weights kept, stays still when broken.
fresh()
rig("Rig", "Arm")
turned("Rig", "Arm", 1.0)
draw("Art", "Rig")
assert ops.weight.automatic(points="ALL") == FIN
at = [m["type"] for m in find("Art").modifiers].index("ARMATURE")
assert ops.object.modifier_remove(index=str(at)) == FIN
pick("Art")
assert ops.layer.make_reference() == FIN
L.active.name = "Copy"
if not L.active.reference["match_original"]:
    assert ops.layer.reference_set(match_original="1") == FIN
was = angle("Copy")
pick("Copy")
assert ops.layer.break_reference() == FIN
assert abs(angle("Copy") - was) < 1e-3 and abs(was) < 1e-3, (was, angle("Copy"))
print("broken reference keeps still: OK")

# --- Symmetrize on a reference of Arm_L remakes Arm_R as a drawing, not a reference to itself.
fresh()
square("Arm_L", 1.0, -3.0)
square("Arm_R", 1.0, 3.0)
right = find("Arm_R").id
pick("Arm_L")
assert ops.layer.make_reference() == FIN
copy = L.active
for l in L.all():
    l.select = False
L.active = copy
assert ops.layer.symmetrize(direction="NEGATIVE_TO_POSITIVE") == FIN
made = next(l for l in L.all() if l.id == right)
assert not made.reference_source or made.reference_source.id != right, "Arm_R refers to itself"
path = os.path.join(tempfile.mkdtemp(), "arms.oanim")
ops.wm.save_copy(filepath=path)
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN
assert next(l for l in L.all() if l.id == right).shape_count == 1
print("symmetrize a reference: OK")

# --- Move to Group with no such group refuses, changing nothing.
fresh()
ops.layer.new_group()
L.active.name = "G"
square("art")
into("art", "G")
pick("art")
before = names()
for bad in ("G", "nan", "-1", "", "1e30", "999999"):
    assert ops.layer.move_to_group(group=bad) == NO and names() == before, (bad, names())
assert ops.layer.move_to_group(group="0") == FIN and "art" in names(), names()
print("move to group refusals: OK")
