"""Actions of bone groups nested in bone groups (the 2026-12-17 sweep): while one is edited, bone groups outside its
own play nothing (an outer group's action played by its Frame included); edits that move, copy or paste layers in or out
of its bone group keep each timeline's keys where they were; switches and Draw Order outside it aren't keyed; and an
outer and an inner group's actions never share a name (their keys would mix in the inner group's channels).

Run with:  OpenAnimate --background --python tests/test_action_nested_groups.py
"""

import oanim

ops = oanim.ops
L = oanim.data.layers


def doc():
    return oanim.data.document


def find(layer):
    return next(l for l in L.all() if l.id == layer.id)


def angle(rig, name):
    return next(b for b in find(rig).bones if b["name"] == name)["angle"]


def close(a, b, eps=1e-4):
    return abs(a - b) < eps


def go(frame):
    doc().frame_current = frame + 1
    doc().frame_current = frame


def fresh():
    ops.wm.read_homefile(confirmed="1")
    doc().auto_key = True
    doc().auto_freeze_keys = False
    doc().frame_current = 0


def bone_group(name, parent=None):
    ops.layer.new_bone()
    g = L.active
    g.name = name
    if parent is not None:
        assert ops.layer.move_to_group(group=str(parent.id)) == {'FINISHED'}
    return find(g)


def add_bone(rig, name, head, tail):
    L.active = find(rig)
    ops.armature.select_none()
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]),
                                 tail_y=str(tail[1]), parent="") == {'FINISHED'}


def drawing(name, parent=None):
    ops.layer.new()
    d = L.active
    d.name = name
    d.add_curve([(5.0, 0.0), (6.0, 0.0)])
    if parent is not None:
        assert ops.layer.move_to_group(group=str(parent.id)) == {'FINISHED'}
    return find(d)


def turn(rig, name, by):
    find(rig).bone_set(name, angle=angle(rig, name) + by)


def warned():
    return oanim.wm.banner_report()


# --- An outer group's action played by its Frame, unkeyed, plays nothing under an inner group's action ------------------
fresh()
body = bone_group("Body")
add_bone(body, "spine", (0, -2), (0, 0))
head = bone_group("Head", body)
add_bone(head, "neck", (0, 0), (0, 1))
arm = bone_group("Arm", body)
add_bone(arm, "upper", (2, 0), (3, 0))
go(0)
rest = {"spine": angle(body, "spine"), "neck": angle(head, "neck"), "upper": angle(arm, "upper")}
L.active = find(body)
assert ops.anim.action_new(name="Wave", layer=str(body.id)) == {'FINISHED'}
doc().frame_current = 10
turn(body, "spine", 1.0)
turn(arm, "upper", 0.6)
turn(head, "neck", 0.3)
go(10)
assert ops.anim.action_set(name="") == {'FINISHED'}
doc().auto_key = False
go(5)
assert ops.anim.action_play_set(name="Wave", layer=str(body.id), frame="10") == {'FINISHED'}
go(5)
assert close(angle(body, "spine"), rest["spine"] + 1.0, 1e-3), "Wave plays on the mainline"
doc().auto_key = True
L.active = find(head)
assert ops.anim.action_new(name="Nod", layer=str(head.id)) == {'FINISHED'}
go(5)
assert close(angle(body, "spine"), rest["spine"], 1e-3), ("Body, outside Nod, plays nothing", angle(body, "spine"))
assert close(angle(arm, "upper"), rest["upper"], 1e-3), ("nor what it keys beside Head", angle(arm, "upper"))
assert close(angle(head, "neck"), rest["neck"], 1e-3), ("nor what it keys inside Head", angle(head, "neck"))
# Setting the outside Frame there is refused, as it can't be kept.
seen = warned()[0]
assert ops.anim.action_play_set(name="Wave", layer=str(body.id), frame="5") == {'CANCELLED'}
assert warned()[0] > seen and warned()[2] == "Not in this action", warned()

# --- Move to Group into and out of the open action's bone group keeps each timeline's keys ----------------------------
fresh()
outer = bone_group("Outer")
add_bone(outer, "spine", (0, 0), (0, 1))
inner = bone_group("Inner", outer)
add_bone(inner, "neck", (0, 1), (0, 2))
loose = drawing("Loose")
doc().frame_current = 10
find(loose).location_x = 3.0
go(10)
L.active = find(inner)
assert ops.anim.action_new(name="Turn", layer=str(inner.id)) == {'FINISHED'}
L.active = find(loose)
assert ops.layer.move_to_group(group=str(inner.id)) == {'FINISHED'}
go(10)
assert close(find(loose).location_x, 0.0), ("in Turn, which keys nothing on it, it shows its setup", find(loose).location_x)
doc().frame_current = 10
find(loose).location_x = -2.0
go(10)
assert close(find(loose).location_x, -2.0), "keyed in Turn"
# Out again while Turn is open: Turn's key stays Turn's, the mainline's its own.
L.active = find(loose)
assert ops.layer.move_to_group(group=str(outer.id)) == {'FINISHED'}
go(10)
assert close(find(loose).location_x, 0.0), ("outside Turn now, it holds its setup", find(loose).location_x)
assert ops.anim.action_set(name="") == {'FINISHED'}
go(10)
assert close(find(loose).location_x, 3.0), ("its mainline key is as it was", find(loose).location_x)

# --- Duplicate of the bone group whose action is open: the copy plays like the original --------------------------------
fresh()
outer = bone_group("Outer")
add_bone(outer, "spine", (0, -2), (0, 0))
inner = bone_group("Inner", outer)
add_bone(inner, "neck", (0, 0), (0, 1))
go(0)
rest = angle(inner, "neck")
doc().frame_current = 10
turn(inner, "neck", 0.4)
go(10)
L.active = find(inner)
assert ops.anim.action_new(name="Nod", layer=str(inner.id)) == {'FINISHED'}
doc().frame_current = 10
find(inner).bone_set("neck", angle=rest + 1.0)
go(10)
L.active = find(inner)
assert ops.layer.duplicate() == {'FINISHED'}
copy = find(L.active)
assert doc().action == "Nod" and close(angle(inner, "neck"), rest + 1.0, 1e-3), "still in Nod"
assert ops.anim.action_set(name="") == {'FINISHED'}
go(10)
assert close(angle(copy, "neck"), rest + 0.4, 1e-3), ("the copy's mainline is the original's", angle(copy, "neck") - rest)
assert ops.anim.action_set(name="Nod", layer=str(copy.id)) == {'FINISHED'}
go(10)
assert close(angle(copy, "neck"), rest + 1.0, 1e-3), ("its Nod is the original's", angle(copy, "neck") - rest)

# --- Copy and Paste of the open action's bone group: the pasted copy's timelines are the original's ----------------------
fresh()
outer = bone_group("Outer")
add_bone(outer, "spine", (0, -2), (0, 0))
inner = bone_group("Inner", outer)
add_bone(inner, "neck", (0, 0), (0, 1))
go(0)
rest = angle(inner, "neck")
doc().frame_current = 10
turn(inner, "neck", 0.4)
go(10)
L.active = find(inner)
assert ops.anim.action_new(name="Nod", layer=str(inner.id)) == {'FINISHED'}
doc().frame_current = 10
find(inner).bone_set("neck", angle=rest + 1.0)
go(10)
L.active = find(inner)
assert ops.layer.copy() == {'FINISHED'}
assert ops.layer.paste() == {'FINISHED'}
pasted = find(L.active)
assert pasted.id != inner.id and doc().action == "Nod"
assert ops.anim.action_set(name="") == {'FINISHED'}
go(10)
assert close(angle(pasted, "neck"), rest + 0.4, 1e-3), ("the pasted mainline", angle(pasted, "neck") - rest)
assert close(angle(inner, "neck"), rest + 0.4, 1e-3), ("the original's mainline", angle(inner, "neck") - rest)
assert ops.anim.action_set(name="Nod", layer=str(pasted.id)) == {'FINISHED'}
go(10)
assert close(angle(pasted, "neck"), rest + 1.0, 1e-3), ("the pasted Nod", angle(pasted, "neck") - rest)

# --- A switch and Draw Order outside the open action aren't keyed; I leaves the switch around it alone ----------------
fresh()
body = bone_group("Body")
add_bone(body, "spine", (0, -2), (0, 0))
ops.layer.new_switch()
sw = L.active
sw.name = "Heads"
assert ops.layer.move_to_group(group=str(body.id)) == {'FINISHED'}
sw = find(sw)
ops.layer.new_bone()
ha = L.active
ha.name = "HeadA"
assert ops.layer.move_to_group(group=str(sw.id)) == {'FINISHED'}
ha = find(ha)
add_bone(ha, "neckA", (0, 0), (0, 1))
ops.layer.new_bone()
hb = L.active
hb.name = "HeadB"
assert ops.layer.move_to_group(group=str(sw.id)) == {'FINISHED'}
add_bone(find(hb), "neckB", (0, 0), (0, 1))
hand = drawing("Hand", body)
go(0)
doc().frame_current = 5
assert ops.layer.switch_set(layer="Heads", child="HeadB") == {'FINISHED'}
go(0)
before = [(k["frame"], k["value"]) for k in find(sw).keyframes("switch")]
L.active = find(ha)
assert ops.anim.action_new(name="Nod", layer=str(ha.id)) == {'FINISHED'}
go(8)
seen = warned()[0]
assert ops.layer.switch_set(layer="Heads", child="HeadA") == {'CANCELLED'}
assert warned()[0] > seen and warned()[2] == "Not in this action", warned()
seen = warned()[0]
assert ops.layer.draw_order_set(layer=str(find(hand).id), mode="FRONT", target=str(find(ha).id)) == {'CANCELLED'}
assert warned()[0] > seen and warned()[2] == "Not in this action", warned()
assert find(hand).keyframes("draw_order") == [], find(hand).keyframes("draw_order")
L.active = find(ha)
find(ha).select_bone("neckA")
turn(ha, "neckA", 0.2)
ops.anim.keyframe_insert()
assert ops.anim.action_set(name="") == {'FINISHED'}
after = [(k["frame"], k["value"]) for k in find(sw).keyframes("switch")]
assert after == before, ("nothing keyed the outside switch's mainline", before, after)
go(8)
assert find(sw).switch_active == "HeadB", find(sw).switch_active

# --- An outer and an inner bone group's actions never share a name ----------------------------------------------------
fresh()
outer = bone_group("Outer")
add_bone(outer, "spine", (0, 0), (0, 1))
inner = bone_group("Inner", outer)
add_bone(inner, "neck", (0, 1), (0, 2))
go(0)
rest = angle(inner, "neck")
L.active = find(outer)
assert ops.anim.action_new(name="Turn", layer=str(outer.id)) == {'FINISHED'}
doc().frame_current = 10
find(inner).bone_set("neck", angle=rest + 1.0)
go(10)
assert ops.anim.action_set(name="") == {'FINISHED'}
L.active = find(inner)
assert ops.anim.action_new(name="Turn", layer=str(inner.id)) == {'FINISHED'}
assert doc().action == "Turn.001", ("named clear of the outer group's", doc().action)
go(10)
assert close(angle(inner, "neck"), rest, 1e-3), ("a new action starts empty", angle(inner, "neck") - rest)
doc().frame_current = 10
find(inner).bone_set("neck", angle=rest - 0.5)
go(10)
assert ops.anim.action_rename(name="Turn.001", to="Turn", layer=str(inner.id)) == {'CANCELLED'}, "renamed onto it"
assert ops.anim.action_set(name="Turn", layer=str(outer.id)) == {'FINISHED'}
go(10)
assert close(angle(inner, "neck"), rest + 1.0, 1e-3), ("the outer's keys are its own", angle(inner, "neck") - rest)
assert ops.anim.action_delete(name="Turn", layer=str(outer.id)) == {'FINISHED'}
assert ops.anim.action_set(name="Turn.001", layer=str(inner.id)) == {'FINISHED'}
go(10)
assert close(angle(inner, "neck"), rest - 0.5, 1e-3), ("deleting the outer's left the inner's", angle(inner, "neck") - rest)
# A bone group with an action can't be moved into one with an action of the same name.
assert ops.anim.action_set(name="") == {'FINISHED'}
go(0)
other = bone_group("Other")
add_bone(other, "tail", (4, 0), (5, 0))
L.active = find(other)
assert ops.anim.action_new(name="Turn.001", layer=str(other.id)) == {'FINISHED'}
assert ops.anim.action_set(name="") == {'FINISHED'}
L.active = find(other)
seen = warned()[0]
assert ops.layer.move_to_group(group=str(find(outer).id)) == {'FINISHED'}, "no clash with Outer's"
L.active = find(inner)
assert ops.layer.move_to_group(group=str(find(other).id)) == {'CANCELLED'}, "Inner's Turn.001 inside Other's"
assert warned()[2] == "Same action name", warned()

# --- Names other paths give keep clear too: a bone renamed, its turn action, Symmetrize, a let-go action ------------------
def names(layer):
    return [a["name"] if isinstance(a, dict) else a for a in find(layer).actions]


def outer_with(action):
    ops.wm.read_homefile(confirmed="1")
    doc().frame_current = 0
    ops.layer.new_bone()
    outer = L.active
    outer.name = "Outer"
    ops.armature.bone_add(name="hip", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
    assert ops.anim.action_new(name=action, layer=str(outer.id)) == {'FINISHED'}
    assert ops.anim.action_set(name="") == {'FINISHED'}
    ops.layer.new_bone()
    inner = L.active
    assert ops.layer.move_to_group(group=str(outer.id)) == {'FINISHED'}
    inner = find(inner)
    L.active = inner
    return outer, inner


# A bone's own action follows its renames: onto an outer group's action's name, the rename is refused.
outer, inner = outer_with("Reach")
ops.armature.bone_add(name="Arm", head_x="2", head_y="0", tail_x="3", tail_y="0", parent="")
find(inner).select_bone("Arm")
assert ops.armature.bone_turn_action_new(direction="CCW") == {'FINISHED'}
assert ops.anim.action_set(name="") == {'FINISHED'}
doc().frame_current = 0
try:
    find(inner).bone_set("Arm", name="Reach")
    raise AssertionError("renamed onto the outer group's action: %s and %s" % (names(inner), names(outer)))
except ValueError as e:
    assert "Outer" in str(e), str(e)
assert [b["name"] for b in find(inner).bones] == ["Arm"] and names(inner) == ["Arm"], (find(inner).bones, names(inner))
# Let go of (unlinked), it is named clear of the outer group's too.
assert ops.anim.action_new(name="Arm (unlinked)", layer=str(outer.id)) == {'FINISHED'}
assert ops.anim.action_set(name="") == {'FINISHED'}
L.active = find(inner)
find(inner).select_bone("Arm")
assert ops.armature.bone_turn_action(direction="CCW", action="") == {'FINISHED'}
assert "Arm (unlinked)" not in names(inner) and "Arm" not in names(inner), names(inner)
# A bone named as the outer group's action: its turn action is named clear of it.
doc().frame_current = 0
L.active = find(inner)
ops.armature.bone_add(name="Reach", head_x="2", head_y="1", tail_x="3", tail_y="1", parent="")
find(inner).select_bone("Reach")
assert ops.armature.bone_turn_action_new(direction="CCW") == {'FINISHED'}
assert doc().action == "Reach 2" and "Reach" not in names(inner), (doc().action, names(inner))
assert ops.anim.action_set(name="") == {'FINISHED'}
# New Action's bone action the same way.
doc().frame_current = 0
L.active = find(inner)
ops.armature.bone_add(name="Grab", head_x="2", head_y="2", tail_x="3", tail_y="2", parent="")
assert ops.anim.action_new(name="Grab", layer=str(outer.id)) == {'FINISHED'}
assert ops.anim.action_set(name="") == {'FINISHED'}
L.active = find(inner)
assert ops.anim.action_new(name="Grab", action_bone="1", layer=str(inner.id)) == {'FINISHED'}
assert doc().action == "Grab 2" and "Grab" not in names(inner), (doc().action, names(inner))
assert ops.anim.action_set(name="") == {'FINISHED'}

# Symmetrize: the copy's action takes its other side's name only where no group around it has that name.
outer, inner = outer_with("Wave_R")
inner.name = "Arm_L"
doc().frame_current = 0
ops.armature.bone_add(name="upper_L", head_x="1", head_y="0", tail_x="2", tail_y="0", parent="")
assert ops.anim.action_new(name="Wave_L", layer=str(inner.id)) == {'FINISHED'}
doc().frame_current = 10
find(inner).bone_set("upper_L", angle=find(inner).bones[0]["setup_angle"] + 0.4)
doc().frame_current = 0
assert ops.anim.action_set(name="") == {'FINISHED'}
L.active = find(inner)
assert ops.layer.symmetrize() == {'FINISHED'}
copy = next(l for l in L.all() if l.name == "Arm_R")
assert names(copy) == ["Wave_L"] and names(outer) == ["Wave_R"], (names(copy), names(outer))

# --- Paste into a bone group with an action of the same name is refused ---------------------------------------------------
def paste_nested_name():
    import oanim
    ops, L = oanim.ops, oanim.data.layers
    def find(l): return next(x for x in L.all() if x.id == l.id)
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document; doc.auto_key = True; doc.frame_current = 0
    ops.layer.new_bone(); outer = L.active; outer.name = "Outer"
    ops.armature.bone_add(name="spine", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
    assert ops.anim.action_new(name="Turn", layer=str(outer.id)) == {'FINISHED'}
    assert ops.anim.action_set(name="") == {'FINISHED'}
    ops.layer.new(); kid = L.active; kid.name = "Kid"; kid.add_curve([(0.0, 0.0), (1.0, 0.0)])
    assert ops.layer.move_to_group(group=str(outer.id)) == {'FINISHED'}
    ops.layer.new_bone(); arm = L.active; arm.name = "Arm"
    assert ops.layer.move_to_group(group="0") == {'FINISHED'}; arm = find(arm); L.active = arm
    ops.armature.bone_add(name="upper", head_x="2", head_y="0", tail_x="3", tail_y="0", parent="")
    assert ops.anim.action_new(name="Turn", layer=str(arm.id)) == {'FINISHED'}
    assert ops.anim.action_set(name="") == {'FINISHED'}
    L.active = find(arm); rr = ops.layer.move_to_group(group=str(outer.id)); print("move", rr, L.active.name, [a["name"] for a in find(arm).actions], [a["name"] for a in find(outer).actions], find(arm).parent); assert rr == {"CANCELLED"}, "moving it in is refused"
    for l in L.all(): l.select = False
    L.active = find(arm); find(arm).select = True
    assert ops.layer.copy() == {'FINISHED'}
    for l in L.all(): l.select = False
    L.active = find(kid); find(kid).select = True
    r = ops.layer.paste()
    ids = {l.id for l in L.all()}
    pasted = [l for l in L.all() if l.type == "BONE" and l.name.startswith("Arm") and l.id != arm.id]
    info = [(p.name, p.parent.name if p.parent else None, [a["name"] for a in p.actions]) for p in pasted]
    print("paste", r, info)
    bad = [i for i in info if i[1] == "Outer" and "Turn" in i[2]]
    assert not bad, f"paste -> {r}: pasted {info} inside Outer, whose actions are {[a['name'] for a in find(outer).actions]}"


paste_nested_name()

# --- Move to Group inside the open action's bone group keeps each layer's frame 0 keys ------------------------------------
def move_inside_keeps_setup_keys():
    import oanim
    ops, L = oanim.ops, oanim.data.layers
    def named(n): return next(l for l in L.all() if l.name == n)
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document; doc.auto_key = True; doc.frame_current = 0
    ops.layer.new_bone(); rig = L.active; rig.name = "Rig"
    ops.armature.bone_add(name="arm", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
    ops.layer.new(); L.active.name = "D1"; L.active.add_curve([(0.0, 0.0), (1.0, 0.0), (1.0, 1.0)])
    assert ops.layer.move_to_group(group=str(rig.id)) == {'FINISHED'}
    ops.layer.new_group(); L.active.name = "G"
    assert ops.layer.move_to_group(group=str(rig.id)) == {'FINISHED'}
    ops.layer.new(); L.active.name = "D2"; L.active.add_curve([(0.0, 0.0), (0.0, 1.0)])
    assert ops.layer.move_to_group(group=str(named("G").id)) == {'FINISHED'}
    assert ops.anim.action_new(name="Wave", layer=str(rig.id)) == {'FINISHED'}
    doc.frame_current = 10
    for n, x in (("D1", 0.5), ("G", 0.3), ("D2", 0.2)):
        L.active = named(n); named(n).location_x = x
    doc.frame_current = 0
    for n in ("D1", "G", "D2"):
        named(n).keyframe_set("position", 0, interp="LINEAR")
    def frame0():
        return {n: [(k["frame"], k["interp"], k["value"]) for k in named(n).keyframes("position") if k["frame"] == 0] for n in ("D1", "G", "D2")}
    before = frame0()
    for l in L.all(): l.select = False
    L.active = named("D1")
    r = ops.layer.move_to_group(group=str(named("G").id))
    after = frame0()
    assert r == {'FINISHED'} and doc.action == "Wave"
    assert after == before, ("frame 0 keys moved to other channels", before, after)


move_inside_keeps_setup_keys()

# --- Pasting references in an open action leaves what they show their originals' ------------------------------------------
def paste_refs_follow():
    import oanim, os, json, zipfile, tempfile
    ops, L = oanim.ops, oanim.data.layers
    def named(n): return [l for l in L.all() if l.name == n]
    def pick(l):
        L.active = l
        for o in L.all(): o.selected = o.id == l.id
    def own():
        p = os.path.join(tempfile.mkdtemp(), "s.oanim"); ops.wm.save_copy(filepath=p)
        d = json.loads(zipfile.ZipFile(p).read("document.json"))["document"]
        out = []
        def walk(ls):
            for l in ls:
                if l.get("reference") is not None:
                    out.append((l["name"], l["reference"].get("own_channels") or []))
                walk(l.get("children", []))
        walk(d["layers"])
        return out
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document; doc.auto_key = True; doc.frame_current = 0
    out = L.active; out.name = "Out"
    ops.layer.new_bone(); rig = L.active; rig.name = "Rig"
    ops.armature.bone_add(name="arm", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
    ops.layer.new(); d = L.active; d.name = "D"; d.add_curve([(0.0, 0.0), (1.0, 0.0), (1.0, 1.0)])
    assert ops.layer.move_to_group(group=str(rig.id)) == {'FINISHED'}
    did = named("D")[0].id
    pick(named("D")[0]); assert ops.layer.make_reference() == {'FINISHED'}
    orig = lambda: next(l for l in L.all() if l.id == did)
    assert ops.anim.action_new(name="Wave", layer=str(rig.id)) == {'FINISHED'}
    doc.frame_current = 9
    orig().scale_x = 0.75
    doc.frame_current = 10; doc.frame_current = 9
    before = own()
    assert all(not o for _, o in before), before
    pick(named("Rig")[0]); ops.layer.copy()
    pick(named("Out")[0]); r = ops.layer.paste()
    after = own()
    assert r == {'FINISHED'} and doc.action == "Wave"
    assert all(not own_ for _, own_ in after), after


paste_refs_follow()

print("action nested groups: ok")
