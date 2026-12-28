"""Copies of switches linked by name show what theirs show: Duplicate on the group's first, which holds the group's keys and lacks the
drawing they name; a live copy of a linked switch, of a group with both, and of a switch whose drawings each have a Mouth, until it is
broken and after; and one pasted, once an action is opened and left.

Run with:  OpenAnimate --background --python tests/test_switch_link_copies.py
"""
import os
import re
import tempfile

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}
folder = tempfile.mkdtemp(prefix="oanim_switch_link_copies_")
COLOURS = {"Smile": "#ff0000", "Open": "#00ff00", "Shut": "#0000ff"}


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
        layer = layers.active
        layer.name, new = d, layer.id
        if d in COLOURS:
            layer.add_curve([(-.2, -.2), (.2, -.2), (.2, .2), (-.2, .2)], closed=True, fill=True)
            c = COLOURS[d]
            layer.set_shape_style(0, fill=tuple(int(c[k:k + 2], 16) / 255 for k in (1, 3, 5)) + (1,), has_outline=False)
        put_in(new, made)
    assert ops.layer.switch_set(layer=str(made), child=pick) == DONE
    if group:
        put_in(made, group)
    return made


def link(*ids):
    only(*ids)
    assert ops.layer.switch_link(layers=",".join(map(str, ids))) == DONE


def fresh():
    global base
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current, doc.auto_key = 0, True
    layers.active.name = "base"
    base = layers.active.id


def shows():
    return {l.id: l.switch_active for l in layers.all() if l.type == "SWITCH"}


def reopen():
    path = os.path.join(folder, "p.oanim")
    assert ops.wm.save_as_mainfile(filepath=path) == DONE
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == DONE


def drawn(frame):
    """The drawings an export shows, by their colours."""
    doc.frame_current = frame
    path = os.path.join(folder, "s.svg")
    assert ops.export.svg(filepath=path, transparent="1") == DONE
    names = {c: n for n, c in COLOURS.items()}
    with open(path, encoding="utf-8") as f:
        return [names[c.lower()] for c in re.findall(r'fill="(#[0-9a-fA-F]{6})"', f.read())]


# --- Duplicate on the group's first: a copy of what it shows, its own drawing where it lacks the one picked ---
fresh()
front = switch("Front", "pqrs", "s")
side = switch("Side", "suvwx", "s")
link(front, side)
for k in "uv":
    assert ops.layer.switch_set(layer=str(side), child=k) == DONE
was = shows()
assert was[front] == "s", was
only(front)
assert ops.layer.duplicate() == DONE
copy = next(i for i in shows() if i not in was)
assert shows()[copy] == "s", shows()
reopen()
assert shows()[copy] == "s" and shows()[front] == "s", shows()

# --- A live copy of a linked switch, and of a group with both; then broken ---
for what in ("first", "second", "group"):
    fresh()
    a = switch("Front", COLOURS, "Smile")
    b = switch("Side", COLOURS, "Smile")
    link(a, b)
    for frame, name in ((0, "Smile"), (5, "Open"), (10, "Shut")):
        doc.frame_current = frame
        assert ops.layer.switch_set(layer=str(a), child=name) == DONE
    doc.frame_current = 0
    of = {"first": a, "second": b}.get(what)
    if what == "group":
        only(a, b)
        assert ops.layer.group() == DONE
        of = layers.active.id
    only(of)
    assert ops.layer.make_reference() == DONE
    ref = layers.active.id
    many = 4 if what == "group" else 3
    for broken in (False, True):
        if broken:
            only(ref)
            assert ops.layer.break_reference() == DONE
        for frame, name in ((0, "Smile"), (5, "Open"), (7, "Open"), (10, "Shut")):
            assert drawn(frame) == [name] * many, (what, "broken" if broken else "live", frame, drawn(frame))

# --- A live copy of a switch whose drawings each have a Mouth, linked by themselves ---
fresh()
only(base)
ops.layer.new_switch()
heads = layers.active.id
layers.active.name = "Heads"
views = []
for name in ("Left", "Right"):
    only(base)
    ops.layer.new_group()
    layers.active.name = name
    views.append(layers.active.id)
    switch("Mouth", COLOURS, "Smile", views[-1])
    put_in(views[-1], heads)
assert ops.layer.switch_set(layer=str(heads), child="Left") == DONE
mouth = next(l.id for l in layers.all() if l.type == "SWITCH" and l.parent and l.parent.id == views[0])
for frame, name in ((0, "Smile"), (5, "Open"), (10, "Shut")):
    doc.frame_current = frame
    assert ops.layer.switch_set(layer=str(mouth), child=name) == DONE
doc.frame_current = 0
only(heads)
assert ops.layer.make_reference() == DONE
for frame, name in ((0, "Smile"), (5, "Open"), (10, "Shut")):
    assert drawn(frame) == [name] * 2, (frame, drawn(frame))

# --- Both pasted beside the first two: an action opened and left changes nothing ---
fresh()
assert ops.layer.new_bone() == DONE
rig = layers.active.id
assert ops.armature.bone_add(name="B1", head_x="0", head_y="0", tail_x="0", tail_y="1", parent="") == DONE
front = switch("Front", "ts", "s", rig)
side = switch("Side", "qpt", "q", rig)
link(front, side)
only(rig)
by_id(rig).select_bone("B1")
assert ops.anim.action_new(name="Act") == DONE
doc.frame_current = 3
assert ops.layer.switch_set(layer=str(front), child="s") == DONE
ops.anim.action_set(name="")
doc.frame_current = 0
only(front, side)
ops.layer.copy()
assert ops.layer.paste() == DONE
was = shows()
assert sorted(was.values()) == ["q", "q", "s", "s"], was
doc.frame_current = 20
only(rig)
assert ops.anim.action_set(name="Act", layer=str(rig)) == DONE
ops.anim.action_set(name="")
doc.frame_current = 0
assert shows() == was, (was, shows())
reopen()
assert shows() == was, (was, shows())

# --- One pasted so follows the group's later picks in that action, and goes on showing them once unlinked ---
doc.frame_current = 0
only(rig)
assert ops.anim.action_set(name="Act", layer=str(rig)) == DONE
doc.frame_current = 3
assert ops.layer.switch_set(layer=str(side), child="p") == DONE
in_action = shows()
assert list(in_action.values()).count("p") == 2, in_action
ops.anim.action_set(name="")
doc.frame_current = 0
pasted = next(i for i, name in was.items() if name == "q" and i != side)
only(pasted)
assert ops.layer.switch_unlink(layer=str(pasted)) == DONE
only(rig)
assert ops.anim.action_set(name="Act", layer=str(rig)) == DONE
doc.frame_current = 3
assert shows() == in_action, ("unlinked, in the action", in_action, shows())
ops.anim.action_set(name="")

# --- One with keys of its own in an action from before it was linked: opened and left, it shows its own drawing still ---
fresh()
assert ops.layer.new_bone() == DONE
rig = layers.active.id
assert ops.armature.bone_add(name="B1", head_x="0", head_y="0", tail_x="0", tail_y="1", parent="") == DONE
front = switch("Front", "ts", "s", rig)
side = switch("Side", "qpt", "q", rig)
only(rig)
by_id(rig).select_bone("B1")
assert ops.anim.action_new(name="Act") == DONE
doc.frame_current = 3
assert ops.layer.switch_set(layer=str(side), child="t") == DONE
ops.anim.action_set(name="")
doc.frame_current = 0
link(front, side)
was = shows()
assert was == {front: "s", side: "q"}, was
doc.frame_current = 20
only(rig)
assert ops.anim.action_set(name="Act", layer=str(rig)) == DONE
ops.anim.action_set(name="")
doc.frame_current = 0
assert shows() == was, ("linked with keys in an action", was, shows())

# --- Both of a pair picked and pasted into another project: linked with each other there, as in a group ---
for grouped in (False, True):
    fresh()
    left, right = switch("Left", "pqr", "p"), switch("Right", "pqr", "p")
    link(left, right)
    doc.frame_current = 8
    assert ops.layer.switch_set(layer=str(left), child="r") == DONE
    doc.frame_current = 0
    only(left, right)
    if grouped:
        assert ops.layer.group() == DONE
    assert ops.layer.copy() == DONE
    fresh()
    assert ops.layer.paste() == DONE
    pair = [l.id for l in layers.all() if l.type == "SWITCH"]
    assert len(pair) == 2 and set(shows().values()) == {"p"}, shows()
    doc.frame_current = 8
    assert set(shows().values()) == {"r"}, (grouped, shows())
    doc.frame_current = 4
    assert ops.layer.switch_set(layer=str(pair[0]), child="q") == DONE
    assert set(shows().values()) == {"q"}, ("picked on one, there", grouped, shows())

print("switch link copies: ok")
