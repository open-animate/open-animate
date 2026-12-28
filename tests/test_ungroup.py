"""Ungroup and Wrap in Bone Group (the layer right-click menu's Ungroup and Wrap In > Bone Group).

Ungroup puts a group's layers where it was, in their order, and removes it; a group nested in another leaves them
in that one. A group that changes what is inside it (moved, faded, masked...) is refused with nothing changed,
since its layers would lose that. A bone group's bones go with it. One undo step puts it all back. Wrap in Bone
Group puts the picked layers into a new bone group where the active one was.

Run with:  OpenAnimate --background --python tests/test_ungroup.py
"""

import oanim

layers = oanim.data.layers
ops = oanim.ops


def drawing(name):
    ops.layer.new()
    l = layers.active
    l.name = name
    l.add_curve([(0.0, 0.0), (0.5, 0.0), (0.5, 0.5)], closed=False)
    return l


def find(name):
    return next((l for l in layers.all() if l.name == name), None)


def top():
    return [l.name for l in layers]


def pick(*names):
    for l in layers.all():
        l.selected = l.name in names
    layers.active = find(names[0])


ops.wm.read_homefile(confirmed="1")
for n in ("a", "b", "c", "d"):
    drawing(n)
order = top()

# b and c grouped, then ungrouped: back where they were, in their order, the group gone.
pick("b", "c")
assert ops.layer.group() == {'FINISHED'}
group = layers.active
G = group.name
assert sorted(l.name for l in group.children) == ["b", "c"]
grouped = top()
assert ops.layer.ungroup() == {'FINISHED'}, "a plain group ungroups"
assert top() == order, f"its layers where it was: {top()} vs {order}"
assert find(G) is None, "the group is gone"
assert {l.name for l in layers.all() if l.selected} >= {"b", "c"}, "its layers are picked after"
# One undo step puts the group back.
ops.ed.undo()
assert top() == grouped and find(G) is not None, f"undo puts the group back: {top()}"

# Nested: the inner group's layers stay in the outer one, where the inner group was.
pick(G)
assert ops.layer.group() == {'FINISHED'}
layers.active.name = "Outer"
pick("d")
ops.layer.move_to_group(group=str(find("Outer").id))
outer_kids = [l.name for l in find("Outer").children]
inner_kids = [l.name for l in find(G).children]
pick(G)
assert ops.layer.ungroup() == {'FINISHED'}
kids = [l.name for l in find("Outer").children]
expect = [n for k in outer_kids for n in (inner_kids if k == G else [k])]
assert kids == expect, f"in the outer group, in their order, where the group was: {kids} vs {expect}"
assert all(find(n).parent.name == "Outer" for n in ("b", "c"))

# A moved group is refused, nothing changed.
pick("Outer")
find("Outer").location_x = 0.25
before = [(l.name, l.parent.name if l.parent else None) for l in layers.all()]
assert ops.layer.ungroup() == {'CANCELLED'}, "a moved group would move its layers"
assert [(l.name, l.parent.name if l.parent else None) for l in layers.all()] == before, "nothing changed"
find("Outer").location_x = 0.0
find("Outer").opacity = 0.5
assert ops.layer.ungroup() == {'CANCELLED'}, "a faded group would fade its layers"
find("Outer").opacity = 1.0
assert ops.layer.ungroup() == {'FINISHED'}, "plain again, it ungroups"
assert find("Outer") is None

# A group that masks another layer is refused: the mask would name nothing, and the layer it masks be gone.
for kind in ("SHAPE", "ALPHA"):
    pick("b", "c")
    assert ops.layer.group() == {'FINISHED'}
    layers.active.name = "Masker"
    pick("d")
    assert ops.mask.add(sources="Masker", kind=kind) == {'FINISHED'}
    before = [(l.name, l.parent.name if l.parent else None, l.masks) for l in layers.all()]
    pick("Masker")
    assert ops.layer.ungroup() == {'CANCELLED'}, "its mask would lose the group"
    assert [(l.name, l.parent.name if l.parent else None, l.masks) for l in layers.all()] == before, "nothing changed"
    said = oanim.wm.banner_report()
    assert '"d" is masked by "Masker"' in str(said), said
    pick("d")
    assert ops.mask.remove(index="0") == {'FINISHED'}
    pick("Masker")
    assert ops.layer.ungroup() == {'FINISHED'} and find("Masker") is None

# A live copy of a group shows what its original holds: broken first, and the message reads so.
pick("a", "b")
assert ops.layer.group() == {'FINISHED'}
layers.active.name = "Shown"
assert ops.layer.make_reference() == {'FINISHED'}
layers.active.name = "Copy"
assert ops.layer.ungroup() == {'CANCELLED'}
said = oanim.wm.banner_report()[3]
assert said.startswith('"Copy" is a live copy, which shows') and "Break Reference first" in said, said
assert ops.layer.delete() == {'FINISHED'}
pick("Shown")
assert ops.layer.ungroup() == {'FINISHED'} and find("Shown") is None

# Not a group: nothing to ungroup.
pick("a")
assert ops.layer.ungroup() == {'CANCELLED'}

# Wrap in Bone Group: a new bone group where the active one was, holding the picked layers.
order = top()
pick("a", "b")
assert ops.layer.wrap_in_bone_group() == {'FINISHED'}
rig = layers.active
assert rig.type == "BONE", rig.type
assert sorted(l.name for l in rig.children) == ["a", "b"]
assert top().index(rig.name) == min(order.index("a"), order.index("b")), f"where its layers were: {top()}"
# A bone group ungroups too, its bones going with it.
pick(rig.name)
assert ops.armature.bone_add() == {'FINISHED'}
assert ops.layer.ungroup() == {'FINISHED'}
assert top() == order, f"{top()} vs {order}"
print("test_ungroup: OK")
