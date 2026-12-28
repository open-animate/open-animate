"""Looking over what live copies show once they are broken, their original deleted, they are copied alone or pushed costs a few
looks at each frame, however many drawings are copied: counted in frames worked out, not in seconds. A copied bone layer gets its
original's bones; one drawing in it, broken alone, stands still, and why is said.

Run with:  OpenAnimate --background --python tests/test_copies_let_go_quickly.py
"""

import math

import _oanim
import oanim

ops, layers, doc, wm = oanim.ops, oanim.data.layers, oanim.data.document, oanim.wm
FIN = {"FINISHED"}


def go(frame):
    doc.frame_current = frame


def the(which):
    return next(layer for layer in layers.all() if layer.id == which)


def alone(which):
    for layer in layers.all():
        layer.selected = layer.id == which
    layers.active = the(which)


def new(end=60):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    go(0)
    doc.auto_key, doc.frame_end = True, end
    ops.anim.keys_deselect_all()
    ops.anim.keys_interpolation_set(interp="LINEAR", hold="0", interval="1")


def square(name, x=0., y=0., wide=.4, into=0):
    ops.layer.select_none()
    assert ops.layer.new() == FIN
    layer = layers.active
    layer.name = name
    layer.add_curve([(x, y), (x + wide, y), (x + wide * .8, y + wide), (x, y + wide * .7)], closed=True, fill=True)
    which = layer.id
    if (layer.parent.id if layer.parent else 0) != into:
        alone(which)
        assert ops.layer.move_to_group(group=str(into)) == FIN
    return which


def rig_of(count, springs=False):
    """A bone layer whose chain of three turns by frame 20, `count` squares along it, each bent by the bones it is over."""
    assert ops.layer.new_bone() == FIN
    rig = layers.active.id
    layers.active.name = "Arm"
    for i in range(3):
        assert ops.armature.bone_add(name=f"B{i + 1}", head_x=str(i * .5), head_y="0", tail_x=str(i * .5 + .5), tail_y="0",
                                     parent=f"B{i}" if i else "") == FIN
        ops.armature.select_none()
    squares = [square(f"s{i}", .1 + 1.1 * i / count, -.1, .3, rig) for i in range(count)]
    for which in squares:
        for x, y in shape(which)[:4]:
            on = min(2, max(0, int(x / .5)))
            the(which).weight_paint((x, y), 1e-4, f"B{on + 1}", weight=.7, normalize=False)
            the(which).weight_paint((x, y), 1e-4, f"B{(on + 1) % 3 + 1}", weight=.3, normalize=False)
    alone(rig)
    if springs:
        for bone in ("B2", "B3"):
            assert ops.armature.constraint_add(type="DYNAMICS", bone=bone) == FIN
    go(20)
    for i, angle in enumerate((40, -30, 50)):
        the(rig).bone_set(f"B{i + 1}", angle=angle)
    go(0)
    return rig, squares


def copy_of(which, aside=.3):
    alone(which)
    assert ops.layer.make_reference() == FIN
    layers.active.name = "copy"
    layers.active.location_x = aside
    return layers.active.id


def shape(which):
    points, curves = the(which).shown()
    return [tuple(p[:2]) for p in points] + [tuple(h) for curve, _ in curves for c in curve for h in c[1:3]]


def film(which, frames):
    shown = []
    for frame in frames:
        go(frame)
        shown.append(shape(which))
    go(0)
    return shown


def furthest(was, now):
    return max(math.dist(p, q) for a, b in zip(was, now, strict=True) for p, q in zip(a, b, strict=True))


def let_go(how, original, copy):
    """How many frames were worked out, and what was said."""
    alone(original if how == "delete" else copy)
    serial, looked = wm.banner_report()[0], _oanim.reference_frames_looked()
    assert {"break": ops.layer.break_reference, "delete": ops.layer.delete, "copy": ops.layer.copy,
            "push": lambda: ops.layer.reference_apply(kind="ALL")}[how]() == FIN
    said = wm.banner_report()
    return _oanim.reference_frames_looked() - looked, said[3] if said[0] != serial else ""


# --- A whole bone layer copied: as many looks for twelve drawings as for two, and what is in it goes on as it did ----------------------
# To frame 20, the last key, and twelve on where nothing moves: as it was and as it is broken.
FRAMES = 21 + 12
for how in ("break", "delete", "copy"):
    looks = {}
    for count in (2, 12):
        new()
        rig, squares = rig_of(count)
        copy = copy_of(rig)
        inside = [child.id for child in the(copy).children]
        was = [film(which, range(0, 24, 4)) for which in inside]
        assert furthest(was[0][:1], was[0][-1:]) > .1
        looks[count], said = let_go(how, rig, copy)
        assert "check the other frames" not in said, (how, count, said)
        if how != "copy":
            assert all(furthest(a, film(which, range(0, 24, 4))) < 2e-3 for a, which in zip(was, inside)), (how, count)
    assert 0 < looks[12] <= looks[2] <= 2 * FRAMES, (how, looks)

# --- One drawing in a copied bone layer broken alone: that has no bones yet, which is said; the others go on ---------------------------
new()
rig, squares = rig_of(2)
copy = copy_of(rig)
one, other = [child.id for child in the(copy).children]
was = film(one, (0, 20)), film(other, (0, 20))
looks, said = let_go("break", rig, one)
assert '"copy" has no bones of its own' in said, said
assert furthest(was[0][:1], film(one, (0, 20))[:1]) < 2e-3 and furthest(was[1], film(other, (0, 20))) < 2e-3

# --- A group in it, broken alone: its two drawings have no bones whichever is broken first, so they aren't broken the other way round too -
new()
rig, squares = rig_of(2)
alone(squares[0])
the(squares[1]).selected = True
assert ops.layer.group() == FIN
copy = copy_of(rig)
grouped = the(copy).children[0]
assert len(grouped.children) == 2, grouped.name
looks, said = let_go("break", rig, grouped.id)
assert '"copy" has no bones of its own' in said, said
# (As it was, and three times what became of it: one of the two is put back where it was with keys of its own.)
assert looks <= 4 * FRAMES + 1, looks

# --- A bone layer deleted takes its actions along: a copy beside it that moved only in one has nothing left to differ on ---------------
for how in ("delete", "break"):
    new()
    rig, squares = rig_of(2)
    go(20)
    for bone in ("B1", "B2", "B3"):
        the(rig).bone_set(bone, angle=0)
    go(0)
    alone(rig)
    assert ops.anim.action_new(name="Wave") == FIN
    go(8)
    the(rig).bone_set("B1", angle=45)
    go(0)
    assert ops.anim.action_set(name="") == FIN
    copy = copy_of(squares[0])
    if the(copy).parent is not None:
        assert ops.layer.move_to_group(group="0") == FIN
    was = film(copy, range(0, 30, 3))
    looks, said = let_go(how, rig, copy)
    assert furthest(was, film(copy, range(0, 30, 3))) < 2e-3, how
    # (Broken, with the bone layer still there, it doesn't go along in that action.)
    assert ("check the other frames" in said) == (how == "break"), (how, said)
    # As it was is worked out once for each timeline (the main one and the action's nine frames), though what became of it is looked at
    # three times: broken, as it is put back, and once put there.
    assert looks <= 4 * (FRAMES + 9), (how, looks)

# --- Carried whole by a bone on the main timeline and bent in an action, both of which the copied bone layer gets ----------------------
new()
rig, squares = rig_of(2)
go(20)
for bone in ("B2", "B3"):
    the(rig).bone_set(bone, angle=0)
go(0)
alone(rig)
assert ops.anim.action_new(name="Wave") == FIN
go(8)
the(rig).bone_set("B2", angle=45)
go(0)
assert ops.anim.action_set(name="") == FIN
copy = copy_of(rig)
inside = the(copy).children[0].id
was = film(inside, range(0, 30, 3))
assert furthest(was[:1], was[-1:]) > .1
looks, said = let_go("break", rig, copy)
assert furthest(was, film(inside, range(0, 30, 3))) < 2e-3
assert "check the other frames" not in said, said

# --- One drawing in it: once, and no further than something moves, in however long an animation ----------------------------------------
for how in ("break", "delete", "copy", "push"):
    new(5000)
    rig, squares = rig_of(3)
    copy = copy_of(squares[0], 0)
    if how == "push":
        assert ops.layer.reference_set(edit_points="1") == FIN
        alone(copy)
        the(copy).set_point(0, (.05, -.2))
    was = film(copy, range(0, 40, 3))
    looks, said = let_go(how, squares[0], copy)
    assert looks <= 2 * FRAMES, (how, looks)
    assert said == "" or "check the other frames" not in said, (how, said)
    if how != "copy":
        assert furthest(was, film(copy, range(0, 40, 3))) < 2e-3, how

# --- Bones on springs, whose frames go by those before, looked at side by side: as they are one after the other -----------------------
new(200)
rig, squares = rig_of(3, springs=True)
copy = copy_of(squares[2], 0)
was = film(copy, range(0, 200, 7))
straight = film(squares[2], range(20, 60))
assert furthest(straight, [straight[-1]] * len(straight)) > .01
looks, said = let_go("break", squares[2], copy)
assert said == "" and looks <= 2 * 201, (looks, said)
assert furthest(was, film(copy, range(0, 200, 7))) < 2e-3

# --- Something that never comes to rest in a long animation: some of its far frames only ----------------------------------------------
new(6000)
art = square("art")
go(10)
the(art).location_x = 1.
go(20)
the(art).location_x = 0.
go(0)
ops.anim.keys_deselect_all()
assert ops.anim.keys_select(layers=str(the(art).id), frame_start="20", frame_end="20") == {'FINISHED'}
assert ops.anim.keys_interpolation_set(interp="CYCLE") == {'FINISHED'}
ops.anim.keys_deselect_all()
copy = copy_of(art, 0)
moving = film(copy, (5003, 5009))
assert furthest(moving[:1], moving[1:]) > .1, moving
looks, said = let_go("break", art, copy)
assert looks <= 2 * 300, looks

print("test_copies_let_go_quickly: OK")
