"""Switches, pins and applied modifiers keep what is there: a copied switch's None and Rig keys, a linked switch's picks in
an action once it is let go of or its group's lead deleted, picks and names of linked switches pasted here and in another
file, the base of clipped layers when a piece is separated from it, the line a Boolean didn't take, springs after a rig
edit, a pinned arm when a bone that has nothing to do with it turns,
a reference broken or pushed with changes in a timeline that isn't open.

Run with:  OpenAnimate --background --python tests/test_picks_pins_applied.py
"""

import json
import math
import os
import re
import tempfile

import oanim

ops, wm = oanim.ops, oanim.wm
FIN, NO = {"FINISHED"}, {"CANCELLED"}
DIR = tempfile.mkdtemp()


def fresh():
    global doc, layers
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc, layers = oanim.data.document, oanim.data.layers
    doc.auto_key, doc.auto_freeze_keys, doc.frame_current = True, False, 0


def go(frame):
    doc.frame_current = frame


def box(x, y, w=1.0):
    return [(x, y), (x + w, y), (x + w, y + w), (x, y + w)]


def only(*picked):
    for layer in layers.all():
        layer.selected = False
    layers.active = picked[0]
    for layer in picked:
        layer.selected = True


def into(group):
    if layers.active.parent is None or layers.active.parent.id != group.id:
        assert ops.layer.move_to_group(group=str(group.id)) == FIN


def switch(name, drawings, group=None):
    if group is None:
        ops.layer.select_none()
    else:
        layers.active = group
    assert ops.layer.new_switch() == FIN
    layers.active.name = name
    made = layers.active
    if group is not None:
        into(group)
    for i, child in enumerate(drawings):
        layers.active = made
        ops.layer.new()
        layers.active.name = child
        layers.active.add_curve(box(i, 0), closed=True, fill=True)
        into(made)
    return made


def shown(layer, frames):
    out = []
    for f in frames:
        go(f)
        out.append(layer.switch_active)
    go(0)
    return out


def bone(rig, name, head, tail, parent=None):
    layers.active = rig
    assert ops.armature.bone_add(name=name, head_x=head[0], head_y=head[1], tail_x=tail[0], tail_y=tail[1],
                                 **({"parent": parent} if parent else {})) == FIN


def new_rig():
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    rig = layers["Rig"]
    for b in list(rig.bones):
        rig.select_bone(b["name"])
        ops.armature.delete()
    return rig


def heads():
    top = switch("Heads", ())
    for view in ("Front", "Side"):
        layers.active = top
        ops.layer.new_group()
        layers.active.name = view
        into(top)
        switch("Mouth", ("Happy", "Sad"), layers[view])
    go(1)
    go(0)


def mouths():
    return {m.parent.name: m for m in layers.all() if m.name == "Mouth"}


def arm():
    rig = new_rig()
    for name, head, tail, parent in (("Hip", (0, 0), (0, .6), None), ("Up", (.2, .6), (.9, 1), "Hip"),
                                     ("Lo", (.9, 1), (1.6, .6), "Up"), ("Hand", (1.6, .6), (1.9, .6), "Lo"),
                                     ("Tip", (1.9, .6), (2.3, .6), "Hand"), ("Turn", (3, 0), (3.5, 0), None)):
        bone(rig, name, head, tail, parent)
    return rig


def pick(rig, *names):
    layers.active = rig
    ops.armature.select_none()
    for i, name in enumerate(names):
        rig.select_bone(name, extend=i > 0)


def ends(rig, name):
    b = [b for b in rig.bones if b["name"] == name][0]
    return b["head"], b["tail"]


def turn(rig, name, degrees):
    pick(rig, name)
    assert ops.armature.rotate(angle=str(degrees)) == FIN


def leave():
    assert ops.anim.action_set(name="") == FIN


def said():
    return str(wm.banner_report())


# --- A copied switch shows nothing where it was set to None
fresh()
s = switch("Mouth", "ABC")
assert ops.layer.switch_set(layer=str(s.id), child="B") == FIN
for f, child in ((8, "C"), (16, "NONE"), (24, "A")):
    go(f)
    assert ops.layer.switch_set(layer=str(s.id), child=child) == FIN
was = shown(s, (0, 8, 16, 20, 24))
assert was[2] is None and was[3] is None, was
only(s)
assert ops.layer.duplicate() == FIN
copy = shown(layers.active, (0, 8, 16, 20, 24))
assert copy[2] is None and copy[3] is None and None not in (copy[0], copy[1], copy[4]), copy


# --- A linked switch let go of, or whose lead is deleted, keeps what was picked in an action
for how in ("unlink", "delete"):
    for view, other in (("Front", "Side"), ("Side", "Front")):
        fresh()
        rig = new_rig()
        bone(rig, "dial", (0, 0), (0, 1))
        heads()
        only(layers["Heads"])
        into(rig)
        go(1)
        go(0)
        assert len(mouths()["Front"].switch_linked) == 2
        ops.layer.switch_set(layer=str(mouths()["Front"].id), child="Happy")
        only(rig)
        pick(rig, "dial")
        assert ops.anim.action_new(name="Act") == FIN
        go(5)
        assert ops.layer.switch_set(layer=str(mouths()["Front"].id), child="Sad") == FIN
        want = shown(mouths()[other], (0, 5, 10))
        assert want[1].startswith("Sad"), want
        leave()
        if how == "unlink":
            assert ops.layer.switch_unlink(layer=str(mouths()[view].id)) == FIN
        else:
            only(layers[view])
            assert ops.layer.delete() == FIN
        only(rig)
        assert ops.anim.action_set(name="Act", layer=str(rig.id)) == FIN
        for name, m in mouths().items():
            got = shown(m, (0, 5, 10))
            assert [g.split()[0] for g in got] == ["Happy", "Sad", "Sad"], (how, view, name, got)
        leave()


# --- A linked switch pasted goes on with its link and its picks, here and in another file
def picked_heads(names=("Happy", "Sad")):
    fresh()
    top = switch("Heads", ())
    for view in ("Front", "Side"):
        layers.active = top
        ops.layer.new_group()
        layers.active.name = view
        into(top)
        switch("Mouth", names, layers[view])
    go(1)
    go(0)
    m = mouths()["Front"]
    for f, i in ((0, 0), (5, 1), (10, 0)):
        go(f)
        assert ops.layer.switch_set(layer=str(m.id), child=names[i]) == FIN
    go(0)


FRAMES = (0, 5, 10)
picked_heads()
only(mouths()["Front"])
assert ops.layer.copy() == FIN and ops.layer.paste() == FIN
new = layers.active
go(1)
go(0)
assert shown(new, FRAMES) == ["Happy", "Sad", "Happy"], shown(new, FRAMES)
assert len(new.switch_linked) == 3, new.switch_linked

for target in ("empty", "another group"):
    picked_heads()
    only(mouths()["Front"])
    assert ops.layer.copy() == FIN
    if target == "empty":
        fresh()
    else:
        picked_heads(("Up", "Down"))
        ops.layer.select_none()
    assert ops.layer.paste() == FIN
    new = layers.active
    go(1)
    go(0)
    assert shown(new, FRAMES) == ["Happy", "Sad", "Happy"], (target, shown(new, FRAMES))

# --- A piece separated from the base of clipped layers doesn't take them with it
fresh()
ops.layer.new()
base = layers.active
base.name = "base"
base.add_curve(box(-2, 0), closed=True, fill=True)
base.add_curve(box(1, 0), closed=True, fill=True)
for name in ("shade", "light"):
    ops.layer.new()
    layers.active.name = name
    layers.active.add_curve(box(-2, 0, 4), closed=True, fill=True)
    layers.active.clip_to_below = True
order = [layer.name for layer in layers.all()]
only(layers["base"])
ops.mesh.select_none()
layers["base"].select_points([4, 5, 6, 7])
assert ops.mesh.separate() == FIN
now = [layer.name for layer in layers.all()]
piece = [n for n in now if n not in order][0]
rest = [n for n in now if n != piece]
assert rest == order, (order, now)
at, below = now.index(piece), now.index("base")
assert not (min(now.index("shade"), now.index("light")) < at < below), now
assert "base" in said() and "clipped" in said(), said()

# --- Apply on a Boolean leaves the line it didn't take, and says when what moves may look different
for fill, line in ((True, False), (False, True), (True, True)):
    fresh()
    for name, x in (("Z", 0), ("A", -.5)):
        ops.layer.new()
        layers.active.name = name
        layers.active.add_primitive("BOX", [(x, 0), (x + 1, 1)], fill=True)
        both = name == "Z"
        layers.active.set_shape_style(0, has_fill=both or fill, has_outline=both or line, line_width=.05)
    assert ops.object.modifier_add(type="BOOLEAN", targets="Z", operation="UNION") == FIN
    assert ops.object.modifier_apply(index="0") == FIN
    z = layers["Z"]
    if fill and line:
        assert z.shape_count == 0, z.shape_count
    else:
        assert z.shape_count == 1, z.shape_count
        style = z.shape_style(0)
        assert (style["has_fill"], style["has_outline"]) == (not fill, not line), style

for moving in ("points", "target", "nothing"):
    for kind in ("BOOLEAN", "BEVEL"):
        fresh()
        for name, x in (("Z", 0), ("A", -.5)):
            ops.layer.new()
            layers.active.name = name
            layers.active.add_primitive("BOX", [(x, 0), (x + 1, 1)], fill=True)
        assert ops.object.modifier_add(type=kind, **({"targets": "Z", "operation": "UNION"} if kind == "BOOLEAN" else {})) == FIN
        if moving != "nothing":
            go(10)
            if moving == "points":
                layers["A"].set_point(0, (-.9, -.2))
            else:
                layers["Z"].location_x = .3
            go(9)
            go(0)
        before = said()
        assert ops.object.modifier_apply(index="0") == FIN
        text = said() if said() != before else ""
        warns = moving == "points" or (moving == "target" and kind == "BOOLEAN")
        assert ("frame 0" in text) == warns, (moving, kind, text)


# --- Springs are worked out again after any edit to the rig
fresh()
rig = arm()
pick(rig, "Tip")
assert ops.armature.constraint_add(type="DYNAMICS", bone="Tip") == FIN
for f, a in ((4, 10), (8, -15), (12, 20)):
    go(f)
    turn(rig, "Hip", a)
go(8)
pick(rig, "Hip", "Turn")
assert ops.armature.bone_fix_new(bones="Hip,Turn") == FIN
turn(rig, "Up", 40)
leave()


def tip():
    go(6)
    go(12)
    return ends(rig, "Tip")[1]


for edit in (lambda: ops.armature.bone_relations_set(bone="Lo", inherit_rotation="0"),
             lambda: ops.armature.bone_fix_set(name=rig.bone_fixes[0]["name"], fade="SMOOTH")):
    before = tip()
    go(8)
    layers.active = rig
    assert edit() == FIN
    after = tip()
    ops.armature.dynamics_clear_cache()
    again = tip()
    assert math.dist(after, again) < 1e-6, (after, again)
    assert math.dist(before, again) > 1e-5, "the edit changes nothing here"

# --- A bone that has nothing to do with a pinned arm keys nothing on it
fresh()
rig = arm()
assert ops.armature.ik_base_add(bone="Hip") == FIN and ops.armature.ik_end_add(bone="Hand") == FIN
assert ops.armature.ik_pin_set(bone="Hand", type="IK_END", to="SCENE") == FIN
rig.select_bone("Turn")
assert ops.armature.bone_turn_action_new(direction="CCW") == FIN
go(20)
turn(rig, "Up", -20)
leave()
go(0)
for f in (10, 20):
    go(f)
    pick(rig, "Up", "Lo", "Hand")
    assert ops.anim.keyframe_insert() == FIN
for f in (5, 15):
    go(f)
    turn(rig, "Turn", 45)
for f in range(25):
    go(f)
    head = ends(rig, "Hand")[0]
    assert math.dist(head, (1.6, .6)) < 1e-3, (f, head)

# --- Break Reference and Push to Original keep what the copy changed in every timeline, not only the open one


def everywhere(layer):
    """Its points and handles as shown, and its opacity, on main and in the action."""
    out = {}
    for name in ("", "Act"):
        only(layers["Rig"])
        assert doc.action == name or ops.anim.action_set(name=name, layer=str(layers["Rig"].id)) == FIN
        for f in (0, 4, 7, 10):
            go(f)
            shown_now = layer.shown()
            out[name, f] = [round(v, 3) for part in shown_now[:2] for item in part for v in flat(item)] + \
                [round(layer.opacity, 3)]
    if doc.action:
        leave()
    go(0)
    return out


def flat(item):
    if isinstance(item, (int, float)) and not isinstance(item, bool):
        return [item]
    return [v for part in item for v in flat(part)] if isinstance(item, (list, tuple)) else []


for do in ("break", "push"):
    for changed in ("", "Act"):
        for opened in ("", "Act"):
            for what in ("points", "handles", "opacity"):
                if do == "break" and what == "opacity":
                    continue
                fresh()
                rig = new_rig()
                bone(rig, "One", (0, 0), (0, 1))
                ops.layer.new()
                layers.active.name = "Art"
                layers.active.add_curve(box(0, 0), closed=True, fill=True)
                into(rig)
                only(layers["Art"])
                assert ops.layer.make_reference() == FIN
                copy = layers.active
                copy.name = "Copy"
                into(rig)
                copy = layers["Copy"]
                only(copy)
                assert ops.layer.reference_set(edit_points="1") == FIN
                only(rig)
                pick(rig, "One")
                assert ops.anim.action_new(name="Act") == FIN
                if not changed:
                    leave()
                go(7)
                only(copy)
                if what == "points":
                    x, y = copy.points[1][:2]
                    copy.set_point(1, (x + .2, y - .1))
                elif what == "handles":
                    x, y = copy.points[1][:2]
                    copy.place_handle(0, 1, "OUT", (x + .3, y + .2), True)
                else:
                    copy.opacity = .4
                go(0)
                if doc.action:
                    leave()
                was = everywhere(copy)
                assert was[changed, 7] != was[changed, 0], (what, changed)
                if opened:
                    only(rig)
                    assert ops.anim.action_set(name=opened, layer=str(rig.id)) == FIN
                only(copy)
                assert (ops.layer.break_reference() if do == "break" else ops.layer.reference_apply()) == FIN
                if doc.action:
                    leave()
                for name in ("Copy", "Art") if do == "push" else ("Copy",):
                    now = everywhere(layers[name])
                    for at in was:
                        assert len(now[at]) == len(was[at]) and \
                            max(abs(a - b) for a, b in zip(now[at], was[at])) < 2e-3, \
                            (do, what, changed, opened, name, at, was[at], now[at])

print("test_picks_pins_applied: all checks passed")
