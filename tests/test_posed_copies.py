"""What is set one way at rest and another in the pose on frame 0 (Edit and Pose) stays so through a copy, a paste, a
conversion to frames and back, Symmetrize and a move to another bone group: only the pose was carried over, and at rest a
switch showed nothing, a Draw Order named another layer, and a drawing jumped.

Run with:  OpenAnimate --background --python tests/test_posed_copies.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
DONE = {'FINISHED'}


def by(i):
    return next(l for l in layers.all() if l.id == i)


def named(n):
    return next(l for l in layers.all() if l.name == n)


def box(x, y=0.0, s=1.0):
    return [(x, y), (x + s, y), (x + s, y + s), (x, y + s)]


def new():
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.auto_key = True


def rest():
    doc.frame_current = 5
    doc.frame_current = 0


def pose():
    rest()
    ops.wm.edit_pose_toggle()


def later():
    doc.frame_current = 25


def drawing(name, x=0.0, group=None):
    if group is None:
        ops.layer.select_none()
    else:
        layers.active = group
    ops.layer.new()
    l = layers.active
    if group is not None and l.parent is None:
        ops.layer.move_to_group(group=str(group.id))
        l = layers.active
    l.name = name
    l.add_curve(box(x), closed=True, fill=True)
    return l


def scene():
    """A group with a switch and two drawings: the switch shows x at rest and z posed, A is in front of B at rest and
    behind the switch posed."""
    new()
    for i in range(6):
        drawing(f"pad{i}")
    ops.layer.select_none()
    ops.layer.new_switch()
    sw = layers.active
    sw.name = "SW"
    for i, n in enumerate("xyz"):
        drawing(n, i + 1.0, sw)
    ops.layer.switch_set(layer=str(sw.id), child="x")
    layers.active = named("pad0")
    a = drawing("A")
    b = drawing("B", .3)
    ops.layer.select_none()
    for l in (sw, a, b):
        l.selected = True
    layers.active = sw
    assert ops.layer.group() == DONE
    layers.active.name = "G"
    assert ops.layer.draw_order_set(layer=str(a.id), mode="FRONT", target=str(b.id)) == DONE
    pose()
    assert ops.layer.switch_set(layer=str(sw.id), child="z") == DONE
    assert ops.layer.draw_order_set(layer=str(a.id), mode="BEHIND", target=str(sw.id)) == DONE
    rest()


def shown(group):
    kids = {c.name[:1]: c.id for c in by(group).children}
    inside = {c.name for c in by(group).children}
    out = []
    for go in (rest, pose, later):
        go()
        order = by(kids["A"]).draw_order
        out.append(((by(kids["S"]).switch_active or "nothing")[:1], order[0], order[1][:1] if order[1] in inside else order))
    return out


scene()
was = shown(named("G").id)
assert was[0] == ("x", "FRONT", "B") and was[1][:2] == ("z", "BEHIND"), was
for how in ("duplicate", "paste", "another project"):
    scene()
    layers.active = named("G")
    ops.layer.select_none()
    layers.active = named("G")
    if how == "duplicate":
        assert ops.layer.duplicate() == DONE
    else:
        assert ops.layer.copy() == DONE
        if how == "another project":
            new()
            for i in range(9):
                drawing(f"n{i}")
            ops.layer.select_none()
        ops.layer.paste()
    now = shown(layers.active.id)
    assert now == was, (how, now, was)

# A alone, copied and pasted beside the others: in front of B at rest and behind the switch posed, as it is. In another project,
# with neither: in no order, though layers there have their numbers. In one with two of those names: by them, at rest too.
for where in ("beside", "another project", "another with both"):
    scene()
    ops.layer.select_none()
    layers.active = next(l for l in layers.all() if l.name == "A")
    assert ops.layer.copy() == DONE
    if where != "beside":
        new()
        for i in range(20):
            drawing(f"n{i}")
        if where == "another with both":
            drawing("SW")
            drawing("B")
        ops.layer.select_none()
    later()
    ops.layer.paste()
    alone = layers.active.id
    for go, order in ((rest, ("FRONT", "B")), (pose, ("BEHIND", "SW")), (later, ("BEHIND", "SW"))):
        go()
        assert by(alone).draw_order == (("NORMAL", "") if where == "another project" else order), (where, order, by(alone).draw_order)

# A switch's keys pointed at another drawing (Replace Keys With): at rest too.
scene()
sw = str(named("SW").id)
assert ops.layer.switch_replace_keys(layer=sw, child="y", **{"from": "x"}) == DONE
rest()
assert named("SW").switch_active == "y", named("SW").switch_active
pose()
assert named("SW").switch_active == "z", named("SW").switch_active


# To frames and back.
def left():
    out = []
    for go in (rest, pose, later):
        go()
        l = named("SW")
        points = l.shown()[0] if l.type == "VECTOR" else named(l.switch_active).shown()[0] if l.switch_active else None
        out.append(round(points[0][0], 3) if points else None)
    return out


scene()
was = left()
assert was[:2] == [1.0, 3.0], was
for convert in (ops.layer.convert_to_fbf, ops.layer.convert_to_switch):
    rest()
    layers.active = named("SW")
    ops.layer.select_none()
    layers.active = named("SW")
    assert convert() == DONE
    assert left() == was, (left(), was)


# Symmetrize: turned, moved and sheared.
def far(a, b):
    return max(math.dist(p[:2], q[:2]) for p, q in zip(a, b))


for what in ("rotation", "location_x", "shear_x"):
    new()
    base = drawing("Base")
    ops.layer.select_none()
    ops.layer.new_group()
    arm = layers.active
    arm.name = "Arm_L"
    hand = drawing("Hand_L", .2, arm)
    by_ = 60 if what == "rotation" else 1
    rest()
    setattr(hand, what, .5 * by_)
    pose()
    setattr(hand, what, -.3 * by_)
    rest()
    layers.active = base
    ops.layer.select_none()
    layers.active = arm
    assert ops.layer.symmetrize() == DONE
    for go in (rest, pose, later):
        go()
        a = [(-p[0], p[1]) for p in named("Hand_L").shown()[0]]
        assert far(a, named("Hand_R").shown()[0]) < 1e-3, (what, go.__name__, far(a, named("Hand_R").shown()[0]))

# Bones moved to another bone group, a drawing on them carried.
new()
ops.layer.select_none()
ops.layer.new_bone()
rig = layers.active
rig.name = "Rig"
for name, x in (("B1", 0), ("B2", 1)):
    ops.armature.select_none()
    assert ops.armature.bone_add(name=name, head_x=str(x), head_y="0", tail_x=str(x + 1), tail_y="0", parent="") == DONE
art = drawing("Art", 1.0, rig)
assert ops.layer.parent_bone_set(bone="B2") == DONE
layers.active = rig
ops.layer.new_bone()
sub = layers.active
if sub.parent is None:
    ops.layer.move_to_group(group=str(rig.id))
    sub = layers.active
sub.name = "Sub"
sub.location_x = .6
sub.rotation = 40
rest()
art.rotation, art.location_x = 20, .1
pose()
art.rotation, art.location_x = -30, -.2
doc.frame_current = 10
art.rotation = 60


def places():
    out = []
    for go in (rest, pose, later):
        go()
        out.append([p[:2] for p in named("Art").shown()[0]])
    return out


was = places()
rest()
layers.active = rig
ops.armature.select_none()
rig.select_bone("B2")
assert ops.armature.move_to_group(target=str(sub.id)) == DONE
now = places()
for a, b, n in zip(was, now, ("rest", "pose", "later")):
    assert far(a, b) < 1e-3, (n, far(a, b))

print("test_posed_copies: all passed")
