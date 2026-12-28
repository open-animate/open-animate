"""A group of several drawings in a switch, ungrouped: where the switch showed the group (its default, its keys, an action's) it shows the
group's top drawing, which is said; hidden ones are passed over, a drawing keyed by itself goes on showing, one deleted before gives its
frames to the group and so to the top one, and switches linked by name do the same.

Run with:  OpenAnimate --background --python tests/test_switch_ungroup_top.py
"""
import oanim

ops, layers, doc, wm = oanim.ops, oanim.data.layers, oanim.data.document, oanim.wm
DONE = {"FINISHED"}


def by_id(which):
    return next(layer for layer in layers.all() if layer.id == which)


def only(*which):
    ops.layer.select_none()
    layers.active = by_id(which[0])
    for one in which:
        by_id(one).selected = True


def child(of, name):
    return next(layer.id for layer in by_id(of).children if layer.name == name)


def put_in(which, group):
    if by_id(which).parent is None or by_id(which).parent.id != group:
        only(which)
        assert ops.layer.move_to_group(group=str(group)) == DONE


def switch(name, inside=None):
    only(base)
    assert ops.layer.new_switch() == DONE
    layers.active.name, made = name, layers.active.id
    for drawing in ("one", "two", "three", "alone"):
        only(base)
        ops.layer.new()
        layers.active.name, new = drawing, layers.active.id
        put_in(new, made)
    if inside:
        put_in(made, inside)
    only(child(made, "one"), child(made, "two"), child(made, "three"))
    assert ops.layer.group() == DONE
    layers.active.name = "Set"
    return made, layers.active.id


def pick(frame, sw, name):
    doc.frame_current = frame
    assert ops.layer.switch_set(layer=str(sw), child=name) == DONE
    doc.frame_current = 0


def shows(sw, frames=(0, 5, 10)):
    out = []
    for frame in frames:
        doc.frame_current = frame
        out.append(by_id(sw).switch_active)
    doc.frame_current = 0
    return out


def fresh():
    global base
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current, doc.auto_key = 0, True
    layers.active.name, base = "base", layers.active.id


for hidden in (False, True):
    fresh()
    sw, group = switch("Mouth")
    pick(0, sw, "Set")
    pick(5, sw, "alone")
    pick(10, sw, "Set")
    order = [layer.name for layer in by_id(group).children]
    if hidden:
        by_id(child(group, order[0])).visible = False
    top = order[1 if hidden else 0]
    only(group)
    assert ops.layer.ungroup() == DONE
    said = wm.banner_report()[3]
    assert f'"Mouth" shows "{top}", the top one, where it showed "Set"' == said, said
    assert shows(sw) == [top, "alone", top], shows(sw)
    assert ops.ed.undo() == DONE and shows(sw) == ["Set", "alone", "Set"]

# --- A drawing keyed before it was grouped shows itself again; deleted, its frames are the group's, and then the top one's -----------------
for deleted in (False, True):
    fresh()
    sw, group = switch("Mouth")
    only(group)
    assert ops.layer.ungroup() == DONE
    pick(0, sw, "alone")
    last = order[-1]
    pick(5, sw, last)
    only(*(child(sw, name) for name in order))
    assert ops.layer.group() == DONE
    group = layers.active.id
    if deleted:
        only(child(group, last))
        assert ops.layer.delete() == DONE
        assert shows(sw) == ["alone", by_id(group).name, by_id(group).name]
    only(group)
    told = wm.banner_report()[0]
    assert ops.layer.ungroup() == DONE
    want = order[0] if deleted else last
    assert shows(sw) == ["alone", want, want], (deleted, shows(sw))
    assert (wm.banner_report()[0] != told) == deleted, wm.banner_report()

# --- In an action ----------------------------------------------------------------------------------------------------------------------
fresh()
only(base)
assert ops.layer.new_bone() == DONE
rig = layers.active.id
sw, group = switch("Mouth", rig)
pick(0, sw, "alone")
only(rig)
assert ops.anim.action_new(name="Act") == DONE
pick(5, sw, "Set")
assert ops.anim.action_set(name="") == DONE
only(group)
assert ops.layer.ungroup() == DONE
only(rig)
assert ops.anim.action_set(name="Act", layer=str(rig)) == DONE
assert shows(sw)[1] == order[0], shows(sw)

# --- Linked by name: each shows its own top drawing where the pair showed the group ---------------------------------------------------------
fresh()
(a, first), (b, second) = switch("Front"), switch("Side")
only(a, b)
assert ops.layer.switch_link(layers=f"{a},{b}") == DONE
pick(0, a, "alone")
pick(5, a, "Set")
assert shows(b)[1:] == ["Set", "Set"], shows(b)
only(first)
assert ops.layer.ungroup() == DONE
assert "the top one" in wm.banner_report()[3], wm.banner_report()
assert shows(a)[1:] == [order[0]] * 2 and shows(b)[1:] == ["Set", "Set"], (shows(a), shows(b))
only(second)
assert ops.layer.ungroup() == DONE
assert shows(a)[1:] == [order[0]] * 2 == shows(b)[1:], (shows(a), shows(b))
print("test_switch_ungroup_top: ok")
