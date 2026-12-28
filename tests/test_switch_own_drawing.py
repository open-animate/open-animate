"""What a switch shows of its own, linked by name and in its copies: its own drawing on frame 0 kept as it is linked (whichever is
active, wherever the playhead is, keyed in an action or not), copied, and held outside the action open; a layer with a whole group in
it copied apart from it; the names only one of them has keyed; a live copy's picks its original's until it has some; a drawing grouped
going on being the one picked; and Symmetrize leaving the others' drawings their names.

Run with:  OpenAnimate --background --python tests/test_switch_own_drawing.py
"""
import json
import os
import tempfile
import zipfile

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}
folder = tempfile.mkdtemp(prefix="oanim_switch_own_drawing_")


def by_id(i):
    return next(l for l in layers.all() if l.id == i)


def only(*ids):
    ops.layer.select_none()
    layers.active = by_id(ids[0])
    for i in ids:
        by_id(i).selected = True


def put_in(child, group):
    if by_id(child).parent is None or by_id(child).parent.id != group:
        only(child)
        assert ops.layer.move_to_group(group=str(group)) == DONE


def switch(name, drawings, pick, group=None):
    only(base)
    assert ops.layer.new_switch() == DONE
    layers.active.name, made = name, layers.active.id
    for d in drawings:
        only(base)
        ops.layer.new()
        layers.active.name, new = d, layers.active.id
        put_in(new, made)
    assert ops.layer.switch_set(layer=str(made), child=pick) == DONE
    if group:
        put_in(made, group)
    return made


def group(name, inside=None):
    only(base)
    assert ops.layer.new_group() == DONE
    layers.active.name, made = name, layers.active.id
    if inside:
        put_in(made, inside)
    return made


def link(*ids):
    only(*ids)
    assert ops.layer.switch_link(layers=",".join(map(str, ids))) == DONE


def pick(frame, sw, name):
    doc.frame_current = frame
    assert ops.layer.switch_set(layer=str(sw), child=name) == DONE
    doc.frame_current = 0


def fresh():
    global base
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current, doc.auto_key = 0, True
    layers.active.name = "base"
    base = layers.active.id


def rig():
    only(base)
    assert ops.layer.new_bone() == DONE
    made = layers.active.id
    layers.active.name = "Rig"
    assert ops.armature.bone_add(name="K", head_x="0", head_y="0", tail_x=".5", tail_y="0", parent="") == DONE
    return made


def act(of):
    """Into the rig's action Act, made the first time."""
    only(of)
    by_id(of).select_bone("K")
    if any(a["name"] == "Act" for a in by_id(of).actions):
        assert ops.anim.action_set(name="Act", layer=str(of)) == DONE
    else:
        assert ops.anim.action_new(name="Act") == DONE


def main():
    doc.frame_current = 0
    ops.anim.action_set(name="")


def shows(sw, frames=(0, 5, 10)):
    """What it shows on the frames, a copy's names as their originals'."""
    out = []
    for f in frames:
        doc.frame_current = f
        name = by_id(sw).switch_active
        out.append(name.split(" ")[0] if name else name)
    doc.frame_current = 0
    return out


def reopen():
    path = os.path.join(folder, "p.oanim")
    assert ops.wm.save_as_mainfile(filepath=path) == DONE
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == DONE


def new_ones(had, kind="SWITCH"):
    return [l.id for l in layers.all() if l.id not in had and l.type == kind]


def ids():
    return {l.id for l in layers.all()}


# --- Linked with either active: each shows what it did where it lacks the name picked ---
for first in (0, 1):
    fresh()
    a, b = switch("A", "sqt", "s"), switch("B", "tpqr", "t")
    pick(3, a, "t")
    was = shows(a, (0, 2, 4)), shows(b, (0, 2, 4))
    link(*((b, a) if first else (a, b)))
    assert (shows(a, (0, 2, 4)), shows(b, (0, 2, 4))) == was, (first, was, shows(a, (0, 2, 4)), shows(b, (0, 2, 4)))
    reopen()
    assert (shows(a, (0, 2, 4)), shows(b, (0, 2, 4))) == was, first

# --- An older file kept it in the switch's value, and the first one's with the group ---
fresh()
a, b = switch("A", "sqt", "q"), switch("B", "tpr", "p")
link(a, b)
pick(0, a, "t")
pick(0, b, "r")
assert (shows(a), shows(b)) == (["q"] * 3, ["r"] * 3)
pick(5, a, "s")
was = shows(a), shows(b)
assert was == (["q", "s", "s"], ["r", "r", "r"]), was
reopen()
path, old = os.path.join(folder, "p.oanim"), os.path.join(folder, "old.oanim")
with zipfile.ZipFile(path) as z:
    parts = {n: z.read(n) for n in z.namelist()}
saved = json.loads(parts["document.json"])
d = saved["document"]
own = {l["id"]: l.pop("switch_own") for l in d["layers"] if "switch_own" in l}
assert len(own) == 2, own
for g in d["switch_links"]:
    g["lead_own"] = own[g["lead"]]
    for l in d["layers"]:
        if l["id"] in own and l["id"] != g["lead"]:
            l["switch"] = own[l["id"]]
parts["document.json"] = json.dumps(saved).encode()
with zipfile.ZipFile(old, "w") as z:
    for n, data in parts.items():
        z.writestr(n, data)
assert ops.wm.open_mainfile(filepath=old, confirmed="1") == DONE
assert (shows(a), shows(b)) == was, (was, shows(a), shows(b))
pick(0, a, "q")
assert shows(b, (0,)) == ["p"], shows(b)

# --- One pasted or duplicated with the playhead past a key shows its own drawing on frame 0 ---
for how in ("paste", "duplicate"):
    fresh()
    a, b = switch("Front", ("Smile", "Open"), "Smile"), switch("Side", ("Shut", "Open"), "Shut")
    link(a, b)
    pick(5, a, "Open")
    had = ids()
    only(b)
    doc.frame_current = 8
    if how == "paste":
        ops.layer.copy()
        assert ops.layer.paste() == DONE
    else:
        assert ops.layer.duplicate() == DONE
    copy = new_ones(had)[0]
    assert shows(b) == ["Shut", "Open", "Open"] == shows(copy), (how, shows(b), shows(copy))

# --- Copied while the group shows another drawing it has, it still goes back to its own where it lacks the one picked ---
for how in ("paste", "duplicate"):
    fresh()
    a, b = switch("Front", ("Smile", "Open"), "Smile"), switch("Side", ("Shut", "Open"), "Shut")
    link(a, b)
    pick(0, a, "Open")
    had = ids()
    only(b)
    if how == "paste":
        ops.layer.copy()
        assert ops.layer.paste() == DONE
    else:
        assert ops.layer.duplicate() == DONE
    copy = new_ones(had)[0]
    assert shows(b, (0,)) == ["Open"] == shows(copy, (0,)), how
    pick(0, a, "Smile")
    assert shows(b, (0,)) == ["Shut"] == shows(copy, (0,)), (how, shows(b, (0,)), shows(copy, (0,)))

# --- In an action it had keys of its own in before it was linked, and outside the action open ---
fresh()
r = rig()
a, b = switch("Front", ("Smile", "Open"), "Smile", r), switch("Side", ("Shut", "Open"), "Shut", r)
out = switch("Out", ("p", "q"), "p"), switch("Beside", ("q", "s", "r"), "q")
link(*out)
pick(3, out[0], "q")
pick(0, out[1], "r")
act(r)
for frame, sw, name in ((8, a, "Smile"), (8, b, "Shut"), (12, a, "Open")):
    doc.frame_current = frame
    assert ops.layer.switch_set(layer=str(sw), child=name) == DONE
main()
link(a, b)
for again in (0, 1):
    if again:
        reopen()
    held = shows(out[0], (0,)), shows(out[1], (0,))
    act(r)
    assert shows(b, (0, 8, 10, 12)) == ["Shut", "Shut", "Shut", "Open"], (again, shows(b, (0, 8, 10, 12)))
    assert (shows(out[0], (8,)), shows(out[1], (8,))) == held, (held, shows(out[0], (8,)), shows(out[1], (8,)))
    main()

# --- Linked by their names, in an action too: a drawing only the second has goes on showing where the first is keyed as it was ---
for turned in (0, 1):
    fresh()
    r = rig()
    only(base)
    ops.layer.new_switch()
    top = layers.active.id
    layers.active.name = "Heads"
    put_in(top, r)
    sides = [group(name, top) for name in (("Left", "Right"), ("Right", "Left"))[turned]]
    a, b = switch("Mouth", "st", "s", sides[turned]), switch("Other", "rst", "s", sides[1 - turned])
    act(r)
    for sw, name in ((a, "s"), (b, "r")):
        doc.frame_current = 8
        assert ops.layer.switch_set(layer=str(sw), child=name) == DONE
    main()
    by_id(b).name = "Mouth"
    only(base)
    ops.layer.new()
    assert by_id(a).switch_linked and by_id(b).switch_linked
    act(r)
    assert shows(a, (0, 8)) == ["s", "s"] and shows(b, (0, 8)) == ["s", "r"], (turned, shows(a, (0, 8)), shows(b, (0, 8)))
    main()

# --- A pick made in an action after they were linked is still what shows once unlinked, not one from before ---
fresh()
r = rig()
a, b = switch("A", "sqt", "t", r), switch("B", "trqp", "t", r)
act(r)
doc.frame_current = 12
assert ops.layer.switch_set(layer=str(b), child="r") == DONE
main()
link(a, b)
act(r)
doc.frame_current = 14
assert ops.layer.switch_set(layer=str(b), child="q") == DONE
was = shows(b, (0, 8, 12, 14))
assert was[-1] == "q", was
main()
assert ops.layer.switch_unlink(layer=str(a)) == DONE
act(r)
assert shows(b, (0, 8, 12, 14)) == was, (was, shows(b, (0, 8, 12, 14)))
main()

# --- A character copied: its linked mouths go together, apart from the one copied, on the main timeline and in an action ---
for how in ("duplicate", "paste"):
    fresh()
    r = rig()
    a, b = switch("A", "st", "s", r), switch("B", "rst", "s", r)
    link(a, b)
    pick(5, a, "t")
    act(r)
    doc.frame_current = 8
    assert ops.layer.switch_set(layer=str(a), child="t") == DONE
    main()
    had = ids()
    only(r)
    if how == "duplicate":
        assert ops.layer.duplicate() == DONE
    else:
        ops.layer.copy()
        assert ops.layer.paste() == DONE
    copied = {by_id(i).name.split(" ")[0]: i for i in new_ones(had)}
    a2, b2 = copied["A"], copied["B"]
    assert shows(a2) == shows(b2) == ["s", "t", "t"], (how, shows(a2), shows(b2))
    assert len(new_ones(had)) == 2
    pick(5, b2, "s")
    assert shows(a2) == ["s", "s", "s"] and shows(a) == shows(b) == ["s", "t", "t"], (how, shows(a2), shows(a))
    copy = new_ones(had, "BONE")[0]
    act(copy)
    doc.frame_current = 8
    assert by_id(a2).switch_active[0] == "t", how
    assert ops.layer.switch_set(layer=str(b2), child="s") == DONE, how
    assert by_id(a2).switch_active[0] == "s", how
    main()
    act(r)
    assert shows(a, (0, 8)) == ["s", "t"], (how, shows(a, (0, 8)))
    main()
    reopen()
    assert shows(a) == ["s", "t", "t"], how


def heads(views):
    """A switch of views, a Mouth in each, linked by themselves: Smile, Open and (the left one's alone) Grin."""
    fresh()
    only(base)
    ops.layer.new_switch()
    top, mouths = layers.active.id, {}
    layers.active.name = "Heads"
    for v in views:
        g = group(v, top)
        mouths[v] = switch("Mouth", ("Smile", "Open", "Grin") if v == "Left" else ("Open", "Shut"), "Open", g)
    assert ops.layer.switch_set(layer=str(top), child="Left") == DONE
    for frame, name in ((0, "Smile"), (5, "Open"), (10, "Grin")):
        pick(frame, mouths["Left"], name)
    return top, mouths


def mouth_in(top, view):
    return next(l.id for l in layers.all() if l.type == "SWITCH" and l.parent and l.parent.name.startswith(view) and
                l.parent.parent and l.parent.parent.id == top)


# --- A drawing only one view has, keyed: its copies show it too, a live one broken or left without its original ---
for views in (("Left", "Right"), ("Right", "Left")):
    for how in ("broken", "deleted", "elsewhere"):
        top, mouths = heads(views)
        was = {v: shows(mouths[v]) for v in views}
        assert was["Left"] == ["Smile", "Open", "Grin"], was
        had = ids()
        only(top)
        if how == "elsewhere":
            ops.layer.copy()
            fresh()
            had = ids()
            assert ops.layer.paste() == DONE
        else:
            assert ops.layer.make_reference() == DONE
        copy = next(i for i in new_ones(had) if by_id(i).name.startswith("Heads"))
        if how != "elsewhere":
            only(copy if how == "broken" else top)
            assert (ops.layer.break_reference() if how == "broken" else ops.layer.delete()) == DONE
        now = {v: shows(mouth_in(copy, v)) for v in views}
        assert now == was, (views, how, was, now)

# --- A pick on a live copy off frame 0 keeps what it showed before it; and one with a drawing deleted from it ---
for linked in (0, 1):
    fresh()
    a, b = switch("Mouth", ("Smile", "Open", "Shut"), "Smile"), switch("Side", ("Smile", "Open"), "Smile")
    if linked:
        link(a, b)
    pick(10, a, "Shut")
    only(a)
    assert ops.layer.make_reference() == DONE
    copy = layers.active.id
    pick(3, copy, "Open")
    assert shows(copy, (0, 2, 3, 12)) == ["Smile", "Smile", "Open", "Shut"], (linked, shows(copy, (0, 2, 3, 12)))
    assert shows(a, (0, 3, 12)) == ["Smile", "Smile", "Shut"]
    only(a)
    assert ops.layer.make_reference() == DONE
    copy = layers.active.id
    only(next(c.id for c in by_id(copy).children if c.name.startswith("Shut")))
    assert ops.layer.delete() == DONE
    was = shows(copy)
    assert was == ["Smile", "Smile", "Smile"], was
    only(copy)
    assert ops.layer.break_reference() == DONE
    assert shows(copy) == was, (linked, was, shows(copy))

# --- Link Switches with a live copy among them ---
for first, keyed in ((0, 0), (1, 0), (0, 1), (1, 1)):
    fresh()
    a, b = switch("Mouth", ("Smile", "Open"), "Smile"), switch("Side", ("Smile", "Open"), "Smile")
    if keyed:
        pick(5, a, "Open")
        pick(5, b, "Open")
    only(a)
    assert ops.layer.make_reference() == DONE
    copy = layers.active.id
    link(*((copy, b) if first else (b, copy)))
    assert shows(copy) == shows(b) == shows(a) == ["Smile"] + [("Smile", "Open")[keyed]] * 2, (first, shows(copy), shows(b))

# --- One unlinked by hand: its live copy, broken, isn't linked again by its name ---
for early in (0, 1):
    top, mouths = heads(("Left", "Right"))
    left, right = mouths["Left"], mouths["Right"]
    copy = 0
    if early:
        only(right)
        assert ops.layer.make_reference() == DONE
        copy = layers.active.id
    assert ops.layer.switch_unlink(layer=str(right)) == DONE
    pick(0, right, "Shut")
    was = shows(left)
    only(right)
    if not early:
        assert ops.layer.make_reference() == DONE
        copy = layers.active.id
    only(copy)
    assert ops.layer.break_reference() == DONE
    only(base)
    ops.layer.new()
    assert shows(left) == was and shows(copy, (0,)) == ["Shut"], (early, was, shows(left), shows(copy, (0,)))
    assert not by_id(copy).switch_linked, early

# --- The drawing picked, grouped or wrapped: the group shows where it did ---
for how in ("group", "wrap_in_bone_group", "wrap_in_switch"):
    for linked in (0, 1):
        fresh()
        a, b = switch("Mouth", ("Smile", "Open"), "Smile"), switch("Side", ("Smile", "Open"), "Smile")
        if linked:
            link(a, b)
        pick(5, a, "Open")
        pick(10, a, "Smile")
        smile = next(c.id for c in by_id(a).children if c.name == "Smile")
        only(smile)
        assert getattr(ops.layer, how)() == DONE

        def holds(frame):
            doc.frame_current = frame
            shown = by_id(a).switch_active
            doc.frame_current = 0
            return shown and shown == by_id(smile).parent.name

        assert [holds(f) for f in (0, 5, 10)] == [True, False, True], (how, linked, [holds(f) for f in (0, 5, 10)])
        if how == "group":
            only(by_id(smile).parent.id)
            assert ops.layer.ungroup() == DONE
            assert shows(a) == ["Smile", "Open", "Smile"], (linked, shows(a))

# --- A group of one drawing (or of one that shows) picked itself, then ungrouped: that drawing shows there ---
for hidden in (False, True):
    fresh()
    a = switch("Mouth", ("Smile", "Open", "Shut"), "Open")
    pick(5, a, "Smile")
    smile = next(c.id for c in by_id(a).children if c.name == "Smile")
    only(smile)
    if hidden:
        shut = next(c for c in by_id(a).children if c.name == "Shut")
        shut.selected, shut.visible = True, False
    assert ops.layer.group() == DONE
    held = by_id(smile).parent
    pick(5, a, "Open")
    pick(10, a, held.name)
    only(held.id)
    assert ops.layer.ungroup() == DONE
    assert shows(a) == ["Open", "Open", "Smile"], (hidden, shows(a))

# --- A drawing duplicated in one linked switch, the copy with a name of its own, renames none in the others ---
fresh()
a, b = switch("Front", ("Smile", "Open"), "Smile"), switch("Side", ("Shut", "Open"), "Shut")
link(a, b)
only(next(c.id for c in by_id(b).children if c.name == "Open"))
assert ops.layer.duplicate() == DONE
assert sorted(c.name for c in by_id(a).children) == ["Open", "Smile"], [c.name for c in by_id(a).children]
assert len({c.name for c in by_id(b).children}) == 3, [c.name for c in by_id(b).children]
pick(0, a, "Open")
assert shows(b, (0,)) == ["Open"], shows(b, (0,))

# --- Symmetrize: the copy's drawings answer to the group's names, and nobody else's are renamed ---
fresh()
a, b = switch("Mouth_L", ("Smile", "Open"), "Smile"), switch("Side", ("Smile", "Open"), "Smile")
link(a, b)
pick(5, b, "Open")
had = ids()
only(a)
assert ops.layer.symmetrize() == DONE
for sw in (a, b, new_ones(had)[0]):
    assert sorted(c.name for c in by_id(sw).children) == ["Open", "Smile"], [c.name for c in by_id(sw).children]
    assert shows(sw) == ["Smile", "Open", "Open"], shows(sw)

print("Switch own drawing tests passed")
