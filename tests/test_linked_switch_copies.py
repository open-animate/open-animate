"""Linked switches, one in a character and one outside it, copied: a character duplicated or pasted without the other goes on
picking its drawings in its own action, and two pasted together keep which of them holds the keys, so nothing an action picked
before they were linked plays again.

Run with:  OpenAnimate --background --python tests/test_linked_switch_copies.py
"""

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
DONE = {'FINISHED'}


def of(ident):
    return next(l for l in layers.all() if l.id == ident)


def alone(ident):
    ops.layer.select_none()
    layers.active = of(ident)


def switch(name, group):
    alone(base)
    assert ops.layer.new_switch() == DONE
    made = layers.active.id
    layers.active.name = name
    for child, x in (("p", 0), ("q", 1)):
        alone(base)
        assert ops.layer.new() == DONE
        layers.active.name = child
        layers.active.add_curve([(x, 0), (x + .4, 0), (x + .4, .4)], closed=True, fill=True)
        assert ops.layer.move_to_group(group=str(made)) == DONE
    alone(made)
    assert ops.layer.switch_set(layer=str(made), child="p") == DONE
    assert ops.layer.move_to_group(group=str(group)) == DONE
    return made


def rig():
    ops.layer.select_none()
    assert ops.layer.new_bone() == DONE
    made = layers.active.id
    layers.active.name = "Rig"
    assert ops.armature.bone_add(name="B", head_x="0", head_y="0", tail_x="0", tail_y="1", parent="") == DONE
    return made


def link(*ids):
    alone(ids[0])
    assert ops.layer.switch_link(layers=",".join(map(str, ids))) == DONE


def new():
    global base
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current, doc.auto_key = 0, True
    base = layers.active.id


def picks(rig_id, switches, name=""):
    """What each shows on some frames of a timeline."""
    alone(rig_id)
    if name:
        assert ops.anim.action_set(name=name, layer=str(rig_id)) == DONE
    out = []
    for doc.frame_current in (0, 8, 20):
        out.append([(of(s).switch_active or "-").split(" ")[0].split(".")[0] for s in switches])
    if name:
        assert ops.anim.action_set(name="") == DONE
    doc.frame_current = 0
    return out


def in_rig(rig_id):
    return [l.id for l in of(rig_id).children if l.type == "SWITCH"]


# --- A character copied without what its mouths are linked with
for mouths in (1, 2):
    for how in ("duplicate", "paste", "another project"):
        new()
        first = rig()
        inside = [switch("In%d" % i, first) for i in range(mouths)]
        link(*inside, switch("Out", 0))
        alone(first)
        of(first).select_bone("B")
        assert ops.anim.action_new(name="Talk") == DONE
        doc.frame_current = 8
        assert ops.layer.switch_set(layer=str(inside[0]), child="q") == DONE
        assert ops.anim.action_set(name="") == DONE
        doc.frame_current = 0
        was = {name: picks(first, inside, name) for name in ("", "Talk")}
        assert was[""] == [["p"] * mouths] * 3 and was["Talk"] == [["p"] * mouths] + [["q"] * mouths] * 2, was
        alone(first)
        had = {l.id for l in layers.all()}
        if how == "duplicate":
            assert ops.layer.duplicate() == DONE
        else:
            assert ops.layer.copy() == DONE
            if how != "paste":
                new()
                had = {base}
            assert ops.layer.paste() == DONE
        copy = next(l.id for l in layers.all() if l.type == "BONE" and l.id not in had)
        copied = in_rig(copy)
        assert len(copied) == mouths
        now = {name: picks(copy, copied, name) for name in was}
        assert now == was, (mouths, how, now)
        if how != "another project":
            assert {name: picks(first, inside, name) for name in was} == was, (mouths, how)

# --- Both copied, where the one outside holds the keys: what the mouth's own action had picked rests on
new()
out = switch("Out", 0)
first = rig()
mouth = switch("In", first)
alone(first)
of(first).select_bone("B")
assert ops.anim.action_new(name="Talk") == DONE
doc.frame_current = 8
assert ops.layer.switch_set(layer=str(mouth), child="q") == DONE
assert ops.anim.action_set(name="") == DONE
doc.frame_current = 0
link(out, mouth)
doc.frame_current = 6
assert ops.layer.switch_set(layer=str(out), child="q") == DONE
doc.frame_current = 0
was = {name: picks(first, [mouth], name) for name in ("", "Talk")}
alone(first)
of(first).selected = of(out).selected = True
assert ops.layer.copy() == DONE
new()
assert ops.layer.paste() == DONE
copy = next(l.id for l in layers.all() if l.type == "BONE")
now = {name: picks(copy, in_rig(copy), name) for name in was}
assert now == was, (was, now)



# --- Two linked, a drawing picked that the one holding the keys lacks: both copied into another project, the other goes on showing it
def drawings(names, x):
    made = []
    for name in names:
        alone(base)
        assert ops.layer.new() == DONE
        layers.active.name = name
        layers.active.add_curve([(x, 0), (x + .4, 0), (x + .4, .4)], closed=True, fill=True)
        made.append(layers.active.id)
    ops.layer.select_none()
    for one in made:
        layers.active = of(one)
        of(one).selected = True
    assert ops.layer.wrap_in_switch() == DONE
    return of(made[0]).parent.id


def shown(sw):
    out = []
    for doc.frame_current in (0, 8, 12):
        out.append((of(sw).switch_active or "-").split(" ")[0].split(".")[0])
    doc.frame_current = 0
    return out


for first in (0, 1):
    new()
    pair = [drawings(("Wide", "Smile"), -1), drawings(("Wide", "Open"), 1)]
    for sw, name in zip(pair, ("Front", "Side")):
        of(sw).name = name
        assert ops.layer.switch_set(layer=str(sw), child="Wide") in (DONE, {'CANCELLED'})
    link(pair[first], pair[1 - first])
    assert ops.layer.switch_set(layer=str(pair[1]), child="Open") == DONE
    assert [shown(sw) for sw in pair] == [["Wide"] * 3, ["Open"] * 3]
    ops.layer.select_none()
    for sw in pair:
        layers.active = of(sw)
        of(sw).selected = True
    assert ops.layer.copy() == DONE
    new()
    assert ops.layer.paste() == DONE
    now = {l.name: shown(l.id) for l in layers.all() if l.type == "SWITCH"}
    assert now == {"Front": ["Wide"] * 3, "Side": ["Open"] * 3}, (first, now)

# --- A linked switch with a drawing grouped in it, pasted or symmetrized: that one ungrouped in the copy, it shows it again
for how in ("paste", "symmetrize"):
    new()
    pair = [drawings(("Lips", "Other", "Shut"), x) for x in (-1, 1)]
    for sw, name in zip(pair, ("Front_L", "Side_L")):
        of(sw).name = name
        assert ops.layer.switch_set(layer=str(sw), child="Lips") in (DONE, {'CANCELLED'})
    link(*pair)
    for doc.frame_current, name in ((8, "Other"), (12, "Lips")):
        assert ops.layer.switch_set(layer=str(pair[0]), child=name) == DONE
    doc.frame_current = 0
    alone(next(c.id for c in of(pair[0]).children if c.name == "Lips"))
    assert ops.layer.group() == DONE
    layers.active.name = "Mouth"
    assert shown(pair[0]) == ["Mouth", "Other", "Mouth"], shown(pair[0])
    had = {l.id for l in layers.all()}
    alone(pair[0])
    if how == "paste":
        assert ops.layer.copy() == DONE
        assert ops.layer.paste() == DONE
    else:
        assert ops.layer.symmetrize() == DONE
    copy = next(l.id for l in layers.all() if l.type == "SWITCH" and l.id not in had)
    assert shown(copy) == ["Mouth", "Other", "Mouth"], (how, shown(copy))
    alone(next(c.id for c in of(copy).children if c.type == "GROUP"))
    assert ops.layer.ungroup() == DONE
    assert shown(copy) == ["Lips", "Other", "Lips"], (how, shown(copy))

# --- The drawing of the one holding the keys put in a group (which changes nothing shown): copied together, all go on as they were
for lead, others in ((0, ("Lips", "Shut")), (1, ("Lips", "Shut")), (0, ("Lips", "Shut", "Wide")), (0, ("Shut", "Lips"))):
    new()
    pair = [drawings(("Lips", "Shut"), -1), drawings(others, 1)]
    for sw, name in zip(pair, ("Front", "Side")):
        of(sw).name = name
        assert ops.layer.switch_set(layer=str(sw), child="Lips") in (DONE, {'CANCELLED'})
    link(pair[lead], pair[1 - lead])
    for doc.frame_current, name in ((8, "Shut"), (12, "Lips")):
        assert ops.layer.switch_set(layer=str(pair[0]), child=name) == DONE
    doc.frame_current = 0
    alone(next(c.id for c in of(pair[lead]).children if c.name.startswith("Lips")))
    assert ops.layer.group() == DONE
    layers.active.name = "Mouth"
    was = {of(sw).name: shown(sw) for sw in pair}
    grouped, other = ("Front", "Side") if lead == 0 else ("Side", "Front")
    assert was == {grouped: ["Mouth", "Shut", "Mouth"], other: ["Lips", "Shut", "Lips"]}, was
    ops.layer.select_none()
    for sw in pair:
        layers.active = of(sw)
        of(sw).selected = True
    assert ops.layer.copy() == DONE
    new()
    assert ops.layer.paste() == DONE
    pasted = {l.name: l.id for l in layers.all() if l.type == "SWITCH"}
    assert {name: shown(i) for name, i in pasted.items()} == was, (lead, others, was, {n: shown(i) for n, i in pasted.items()})
    # (Linked still: a pick on one is the other's.)
    doc.frame_current = 12
    assert ops.layer.switch_set(layer=str(pasted[other]), child="Shut") == DONE
    assert {name: shown(i)[2] for name, i in pasted.items()} == {"Front": "Shut", "Side": "Shut"}, (lead, others)

# --- Three linked, the last of them with the first drawing of one side only: cut and pasted, each goes on showing its own. The name of
# a drawing keyed is taken from one that changes to it there, not from one that shows its only drawing for want of that one
assert ops.wm.read_homefile(confirmed="1") == DONE
doc.frame_current, doc.auto_key = 0, True
base = layers.active.id
made = []
for name, children in (("Back", "qp"), ("Side", "q"), ("Front", "srq")):
    alone(base)
    assert ops.layer.new_switch() == DONE
    made.append(layers.active.id)
    layers.active.name = name
    for child in children:
        alone(base)
        assert ops.layer.new() == DONE
        layers.active.name = child
        layers.active.add_curve([(0, 0), (.4, 0), (.4, .4)], closed=True, fill=True)
        assert ops.layer.move_to_group(group=str(made[-1])) == DONE
made.reverse()  # (Front, Side, Back; Back is on top.)


def child_of(switch, start):
    return next(c.name for c in of(switch).children if c.name.split(" ")[0].split(".")[0] == start)


def all_shown(ids):
    out = {}
    for i in ids:
        for doc.frame_current in (0, 3, 5):
            out.setdefault(of(i).name.split(" ")[0].split(".")[0], []).append((of(i).switch_active or "-").split(" ")[0].split(".")[0])
    doc.frame_current = 0
    return out


alone(made[0])
assert ops.layer.switch_set(layer=str(made[0]), child=child_of(made[0], "s")) == DONE
assert ops.layer.switch_set(layer=str(made[2]), child=child_of(made[2], "p")) == DONE
doc.frame_current = 3
assert ops.layer.switch_set(layer=str(made[0]), child=child_of(made[0], "r")) == DONE
doc.frame_current = 0
alone(made[1])
assert ops.layer.switch_link(layers=",".join(map(str, made))) == DONE
was = all_shown(made)
assert was["Front"] == ["s", "r", "r"], was
ops.layer.select_none()
for i in made:
    of(i).selected = True
assert ops.layer.copy() == DONE
assert ops.layer.delete() == DONE
had = {l.id for l in layers.all()}
assert ops.layer.paste() == DONE
now = all_shown([l.id for l in layers.all() if l.type == "SWITCH" and l.id not in had])
assert now == was, (was, now)

print("test_linked_switch_copies: all passed")
