"""Symmetrize Layers finds a layer's other side by the groups it is in, each named for a side taken as its other side's:
Face_L / Brow_L goes with Face_R / Brow_R. Numbers the app adds to a name taken ("Face_R 1") don't matter, a drawing
never replaces a group, nor a layer one in groups that have nothing to do with its own; with none there it is made in
that group, in the order its neighbours are in, and a copy left beside its source by mistake moves over there. In another
bone group its weights and keys go to that one's bones and actions. Mirror X goes with the same layer.

Run with:  OpenAnimate --background --python tests/test_symmetrize_by_folder.py
"""

import _oanim
import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
FIN = {'FINISHED'}


def path(l):
    names = []
    while l:
        names.append(l.name)
        l = l.parent
    return "/".join(reversed(names))


def at(where):
    found = [l for l in layers.all() if path(l) == where]
    assert len(found) == 1, (where, sorted(path(l) for l in layers.all()))
    return found[0]


def has(where):
    return any(path(l) == where for l in layers.all())


def inside(where):
    return [c.name for c in at(where).children]


def fresh():
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0


def put(layer_id, group):
    for l in layers.all():
        l.selected = l.id == layer_id
    layers.active = next(l for l in layers.all() if l.id == layer_id)
    now = layers.active.parent.id if layers.active.parent else 0
    want = at(group).id if group else 0
    if now != want:
        assert ops.layer.move_to_group(group=str(want)) == FIN, (group, want)
    return next(l for l in layers.all() if l.id == layer_id)


def group(where, bones=False):
    parent, _, name = where.rpartition("/")
    assert (ops.layer.new_bone() if bones else ops.layer.new_group()) == FIN
    l = put(layers.active.id, parent)
    l.name = name
    return l


def draw(where, x, y=0.0, size=0.2):
    """A triangle with its corner at x, y, pointing away from the middle."""
    parent, _, name = where.rpartition("/")
    assert ops.layer.new() == FIN
    l = put(layers.active.id, parent)
    l.name = name
    out = size if x > 0 else -size
    l.add_curve([(x, y), (x + out, y), (x, y + 2 * size)], closed=True, fill=True)
    return l


def corner(where):
    """The corner nearest the middle, on the page."""
    l = at(where)
    return tuple(round(v, 3) + 0.0 for v in min((l.to_document(p) for p in l.evaluated()[0]), key=lambda p: (abs(p[0]), p[1])))


def order(where, names):
    """Puts a group's layers in this order, top first."""
    g = at(where).id
    for name in reversed(names):
        l = next(c for c in at(where).children if c.name == name)
        for m in layers.all():
            m.selected = m.id == l.id
        for group_id in (0, g):
            layers.active = next(m for m in layers.all() if m.id == l.id)
            assert ops.layer.move_to_group(group=str(group_id)) == FIN
    assert inside(where) == list(names), inside(where)


def symmetrize(where, **kw):
    l = at(where)
    for m in layers.all():
        m.selected = m.id == l.id
    layers.active = l
    assert ops.layer.symmetrize(**kw) == FIN, where


def tells(where):
    return _oanim.symmetrize_tells(at(where).id)


# --- A new one goes in the other side's group, among the same neighbours ------------------------------------------------
fresh()
for side, x in (("_L", 1.0), ("_R", -1.0)):
    group("Face" + side)
    draw("Face%s/Lash%s" % (side, side), x)
    draw("Face%s/Lid%s" % (side, side), x, 1.0)
draw("Face_L/Brow_L", 1.0, 2.0)
order("Face_L", ("Lash_L", "Brow_L", "Lid_L"))
order("Face_R", ("Lash_R", "Lid_R"))
symmetrize("Face_L/Brow_L")
assert inside("Face_L") == ["Lash_L", "Brow_L", "Lid_L"], inside("Face_L")
assert inside("Face_R") == ["Lash_R", "Brow_R", "Lid_R"], inside("Face_R")
assert corner("Face_R/Brow_R") == (-1.0, 2.0), corner("Face_R/Brow_R")
# Again: the same one remade, not another.
kept = at("Face_R/Brow_R").id
symmetrize("Face_L/Brow_L")
assert at("Face_R/Brow_R").id == kept and len(inside("Face_R")) == 3

# --- Undone and redone, as any step is -----------------------------------------------------------------------------------
ops.ed.undo()
ops.ed.undo()
assert not has("Face_R/Brow_R")
ops.ed.redo()
assert has("Face_R/Brow_R")

# --- At the bottom of its group, it goes under what it is under -------------------------------------------------------
draw("Face_L/Shade_L", 1.0, 3.0)
order("Face_L", ("Lash_L", "Brow_L", "Lid_L", "Shade_L"))
symmetrize("Face_L/Shade_L")
assert inside("Face_R")[-1] == "Shade_R", inside("Face_R")

# --- Groups in groups, with the numbers the app adds, and one with no side ----------------------------------------------
fresh()
for side, x, inner in (("_L", 1.0, "Eye_L"), ("_R", -1.0, "Eye_R 1")):
    group("Eye" + side)
    group("Eye%s/Details" % side if side == "_L" else "Eye_R/Details 1")
    where = "Eye_L/Details/Eye_L" if side == "_L" else "Eye_R/Details 1/Eye_R 1"
    group(where)
    draw(where + "/White" + side, x)
draw("Eye_L/Details/Eye_L/Brow_L", 1.0, 2.0)
symmetrize("Eye_L/Details/Eye_L/Brow_L")
assert "Brow_R" in inside("Eye_R/Details 1/Eye_R 1"), [path(l) for l in layers.all()]
assert "Brow_R" not in inside("Eye_L/Details/Eye_L")
# And back: from the numbered side.
symmetrize("Eye_R/Details 1/Eye_R 1/White_R")
assert inside("Eye_L/Details/Eye_L").count("White_L") == 1 and len(inside("Eye_L/Details/Eye_L")) == 2
# The inner group makes the inner group anew, not the one around it.
symmetrize("Eye_L/Details/Eye_L")
assert has("Eye_R/Details 1/Eye_R 1/Brow_R"), [path(l) for l in layers.all()]

# --- A copy beside its source, where the other side's group is there, moves into it, still what bends the layer there ---
fresh()
for side, x in (("_L", 1.0), ("_R", -1.0)):
    group("Face" + side)
    draw("Face%s/Brow%s" % (side, side), x)
draw("Face_L/Warp_L", 1.0, 2.0)
draw("Face_L/Warp_R", -1.0, 2.0, 0.1)
stray = at("Face_L/Warp_R").id
assert "Moves" in tells("Face_L/Warp_L") and "Face_R" in tells("Face_L/Warp_L"), tells("Face_L/Warp_L")
symmetrize("Face_L/Warp_L")
assert not has("Face_L/Warp_R") and at("Face_R/Warp_R").id == stray, [path(l) for l in layers.all()]
assert corner("Face_R/Warp_R") == (-1.0, 2.0)
assert "Replaces" in tells("Face_L/Warp_L"), tells("Face_L/Warp_L")

# --- A drawing never takes a group's place, nor a group a drawing's ------------------------------------------------------
fresh()
group("Arm_L")
draw("Arm_L/Arm_L", 1.0)
draw("Arm_L/Hand_L", 1.0, 1.0)
symmetrize("Arm_L")
hand, whole = at("Arm_R/Hand_R").id, at("Arm_R").id
drawn = next(c.id for c in at("Arm_R").children if c.id != hand)
symmetrize("Arm_L/Arm_L")
assert at("Arm_R").id == whole and {c.id for c in at("Arm_R").children} == {hand, drawn}, [path(l) for l in layers.all()]
fresh()
draw("Ear_L", 1.0)
group("Ear_R")
draw("Ear_R/Fur", -1.0)
symmetrize("Ear_L")
assert has("Ear_R/Fur"), [path(l) for l in layers.all()]
assert has("Ear_R 1"), "made beside, under a free name"
symmetrize("Ear_L")
assert not has("Ear_R 2"), "and remade there"

# --- Nor one in other groups: a boot's Base_L leaves the glove's Base_R be ----------------------------------------------
fresh()
for name in ("Glove", "Boot"):
    for side, x in (("_L", 1.0), ("_R", -1.0)):
        group(name + side)
draw("Glove_L/Base_L", 1.0)
draw("Glove_R/Base_R", -1.0, 0.0, 0.3)
draw("Boot_L/Base_L", 1.0, -3.0)
glove = at("Glove_R/Base_R").id
symmetrize("Boot_L/Base_L")
assert corner("Glove_R/Base_R") == (-1.0, 0.0) and at("Glove_R/Base_R").id == glove
assert inside("Boot_R") == ["Base_R 1"], inside("Boot_R")
assert corner("Boot_R/Base_R 1") == (-1.0, -3.0)
symmetrize("Boot_L/Base_L")
assert inside("Boot_R") == ["Base_R 1"], inside("Boot_R")

# --- The two sides in groups with no side (one behind the body, one in front) are still each other's --------------------
fresh()
group("Front")
group("Back")
draw("Front/Arm_L", 1.0)
draw("Back/Arm_R", -1.0, 0.0, 0.1)
back = at("Back/Arm_R").id
symmetrize("Front/Arm_L")
assert at("Back/Arm_R").id == back and inside("Front") == ["Arm_L"], [path(l) for l in layers.all()]

# --- No group for the other side: beside it, as before, and it says why -------------------------------------------------
fresh()
group("Face_L")
draw("Face_L/Brow_L", 1.0)
assert "beside" in tells("Face_L/Brow_L") and "Face_R" in tells("Face_L/Brow_L"), tells("Face_L/Brow_L")
symmetrize("Face_L/Brow_L")
assert sorted(inside("Face_L")) == ["Brow_L", "Brow_R"]

# --- A group that holds both sides (a head turned left, and one turned right) keeps them ---------------------------------
fresh()
for turn in ("Turn_L", "Turn_R"):
    group(turn)
    draw(turn + "/Ear_L", 1.0)
    draw(turn + "/Ear_R", -1.0, 0.0, 0.1)
was = {path(l): l.id for l in layers.all()}
other = [tuple(p) for p in at("Turn_R/Ear_R").evaluated()[0]]
symmetrize("Turn_L/Ear_L")
assert {path(l): l.id for l in layers.all()} == was
assert [tuple(p) for p in at("Turn_R/Ear_R").evaluated()[0]] == other, "the other head's is its own"

# --- Into another bone group: across from where it is, on that one's bones, its keys in that one's action ---------------
fresh()
group("Arm_L", bones=True)
ops.armature.bone_add(name="Upper_L", head_x="1", head_y="0", tail_x="2", tail_y="0", parent="")
draw("Arm_L/Skin_L", 1.0)
group("Arm_R", bones=True)
# (Its bones made by hand, in another order, so the ids aren't the left one's.)
ops.armature.bone_add(name="Spare", head_x="-4", head_y="2", tail_x="-5", tail_y="2", parent="")
ops.armature.bone_add(name="Upper_R", head_x="-1", head_y="0", tail_x="-2", tail_y="0", parent="")
draw("Arm_R/Skin_R", -1.0)
draw("Arm_L/Patch_L", 1.2, 0.0, 0.1)
layers.active = at("Arm_L/Patch_L")
assert ops.layer.parent_bone_set(bone="Upper_L") == FIN
for side in ("L", "R"):
    layers.active = at("Arm_" + side)
    assert ops.anim.action_new(name="Swell_" + side) == FIN
doc.action = "Swell_L"
layers.active = at("Arm_L/Patch_L")
doc.frame_current = 10
at("Arm_L/Patch_L").opacity = 0.25
at("Arm_L/Patch_L").keyframe_insert("opacity")
doc.action = ""
doc.frame_current = 0
symmetrize("Arm_L/Patch_L")
patch = at("Arm_R/Patch_R")
assert patch.parent_bone == "Upper_R", patch.parent_bone
assert corner("Arm_R/Patch_R") == (-1.2, 0.0), corner("Arm_R/Patch_R")
layers.active = at("Arm_R")
doc.action = "Swell_R"
doc.frame_current = 10
assert abs(at("Arm_R/Patch_R").opacity - 0.25) < 1e-4, at("Arm_R/Patch_R").opacity
doc.action = ""
doc.frame_current = 0

# --- What it shows and is masked by goes by the groups too ----------------------------------------------------------------
fresh()
for name in ("Boot", "Glove"):
    for side, x in (("_L", 1.0), ("_R", -1.0)):
        group(name + side)
        draw("%s%s/%s" % (name, side, "Base" + side if name == "Boot" else "Cut" + side), x)
draw("Glove_L/Base_L", 1.0, 2.0)
draw("Glove_R/Base_R", -1.0, 2.0)
draw("Glove_L/Dots_L", 1.0, 2.0)
layers.active = at("Glove_L/Dots_L")
assert ops.mask.add(sources=str(at("Glove_L/Base_L").id)) == FIN
symmetrize("Glove_L/Dots_L")
row = str(at("Glove_R/Dots_R").masks)
assert str(at("Glove_R/Base_R").id) in row or at("Glove_R/Base_R").name in row, row

# --- Mirror X goes with the same layer: the boot's, not the glove's -------------------------------------------------------
fresh()
for name, y in (("Glove", 2.0), ("Boot", 0.0)):
    for side, x in (("_L", 1.0), ("_R", -1.0)):
        group(name + side)
        draw("%s%s/Base%s" % (name, side, side), x, y)
draw("Boot_L/Heel_L", 1.0, -2.0)
draw("Glove_R/Heel_R", -1.0, -2.0)
draw("Glove_L/Heel_L", 1.0, -2.0)
draw("Boot_L/Toe_L", 1.0, -3.0)
draw("Glove_R/Toe_R", -1.0, -3.0)
boot, glove = at("Boot_L/Base_L"), at("Glove_R/Base_R")
for l in layers.all():
    l.selected = l.id == boot.id
layers.active = boot
assert ops.layer.mirror_x_set(on="1") == FIN
assert at("Boot_R/Base_R").mirror_x and not glove.mirror_x, "the pair's two together"
# A drawing with no other side in the group it would be in edits only itself.
heel = at("Boot_L/Heel_L")
layers.active = heel
for l in layers.all():
    l.selected = l.id == heel.id
assert ops.layer.mirror_x_set(on="1") == FIN
assert not at("Glove_R/Heel_R").mirror_x
# Nor where the one in the other group is nobody's.
toe = at("Boot_L/Toe_L")
layers.active = toe
for l in layers.all():
    l.selected = l.id == toe.id
assert ops.layer.mirror_x_set(on="1") == FIN
assert toe.mirror_x and not at("Glove_R/Toe_R").mirror_x

print("symmetrize by folder ok")
