"""While an action of a bone layer is edited, every layer outside that bone layer holds its setup pose (frame 0): a bone
group beside it, the groups around it and the camera don't play their mainline under the action (in a rig, a bone group nested beside the head played its mainline while the head turn was edited). Off the
setup frame an edit to one of them isn't kept, as it can't be keyed there: it is put back and the status bar says
why. On frame 0, the shared setup, it is kept.

Run with:  OpenAnimate --background --python tests/test_action_outside_hold.py
"""

import math
import os
import tempfile

import oanim

ops = oanim.ops
L = oanim.data.layers


def find(layer):
    return next(l for l in L.all() if l.id == layer.id)


def angle(rig, name):
    return next(b for b in find(rig).bones if b["name"] == name)["angle"]


def first(layer):
    return tuple(find(layer).shown()[0][0])


def where(layer):
    return (find(layer).location_x, find(layer).location_y)


def close(a, b, eps=1e-4):
    if isinstance(a, (tuple, list)):
        return len(a) == len(b) and all(close(x, y, eps) for x, y in zip(a, b))
    return abs(a - b) < eps


def go(frame):
    doc = oanim.data.document
    doc.frame_current = frame + 1
    doc.frame_current = frame


def scene():
    """A rig: bone group "Body" around a bone group "Head" (its action "Turn") and a plain group holding a
    bone group "Arm" beside it. On the mainline the arm turns, the body moves and the camera pans by frame 10; in
    "Turn" the head bone turns by frame 10."""
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.auto_key = True
    doc.auto_freeze_keys = False
    doc.frame_current = 0
    ops.layer.new_bone()
    body = L.active
    body.name = "Body"
    ops.layer.new_bone()
    head = L.active
    head.name = "Head"
    assert ops.layer.move_to_group(group=str(body.id)) == {'FINISHED'}
    head = find(head)
    L.active = head
    ops.armature.bone_add(name="neck", head_x="0", head_y="1", tail_x="0", tail_y="2", parent="")
    ops.layer.new()
    face = L.active
    face.name = "Face"
    face.add_curve([(0.0, 1.5), (0.0, 2.0)])
    assert ops.layer.move_to_group(group=str(head.id)) == {'FINISHED'}
    L.active = find(face)
    assert ops.weight.automatic() == {'FINISHED'}
    ops.layer.new_group()
    side = L.active
    side.name = "Side"
    assert ops.layer.move_to_group(group=str(body.id)) == {'FINISHED'}
    ops.layer.new_bone()
    arm = L.active
    arm.name = "Arm"
    assert ops.layer.move_to_group(group=str(find(side).id)) == {'FINISHED'}
    arm = find(arm)
    L.active = arm
    ops.armature.bone_add(name="upper", head_x="2", head_y="0", tail_x="3", tail_y="0", parent="")
    ops.layer.new()
    hand = L.active
    hand.name = "Hand"
    hand.add_curve([(2.5, 0.0), (3.0, 0.0)])
    assert ops.layer.move_to_group(group=str(arm.id)) == {'FINISHED'}
    L.active = find(hand)
    assert ops.weight.automatic() == {'FINISHED'}
    go(0)
    rest = {"upper": angle(arm, "upper"), "neck": angle(head, "neck"), "hand": first(hand), "face": first(face),
            "body": where(body), "camera": tuple(oanim.data.camera.position)}
    # The mainline.
    doc.frame_current = 10
    find(arm).bone_set("upper", angle=rest["upper"] + 1.0)
    find(body).location_x = 0.5
    oanim.data.camera.position = (1.0, 1.0)
    go(10)
    main = {"upper": angle(arm, "upper"), "hand": first(hand), "body": where(body),
            "camera": tuple(oanim.data.camera.position)}
    assert close(main["upper"], rest["upper"] + 1.0) and not close(main["hand"], rest["hand"]), main
    assert not close(main["body"], rest["body"]) and not close(main["camera"], rest["camera"]), main
    # Head's action.
    L.active = find(head)
    assert ops.anim.action_new(name="Turn", layer=str(head.id)) == {'FINISHED'} and doc.action == "Turn"
    doc.frame_current = 10
    find(head).bone_set("neck", angle=rest["neck"] + 0.5)
    go(10)
    return doc, body, head, face, arm, hand, rest, main


# --- Outside the action everything holds its setup; inside, the action plays -------------------------------------------
doc, body, head, face, arm, hand, rest, main = scene()
for f in (0, 5, 10, 20):
    go(f)
    assert close(angle(arm, "upper"), rest["upper"]), ("the arm beside the head holds its setup", f, angle(arm, "upper"))
    assert close(first(hand), rest["hand"]), ("what the arm bends holds too", f, first(hand))
    assert close(where(body), rest["body"]), ("the group around holds", f, where(body))
    assert close(tuple(oanim.data.camera.position), rest["camera"]), ("the camera holds", f)
go(10)
assert close(angle(head, "neck"), rest["neck"] + 0.5), ("the head plays the action", angle(head, "neck"))
assert not close(first(face), rest["face"]), "and what it bends"
go(5)
assert close(angle(head, "neck"), rest["neck"] + 0.25), angle(head, "neck")

# Back on the mainline, everything plays it again.
assert ops.anim.action_set(name="") == {'FINISHED'}
go(10)
assert close(angle(arm, "upper"), main["upper"]) and close(first(hand), main["hand"]), "the mainline plays again"
assert close(where(body), main["body"]) and close(tuple(oanim.data.camera.position), main["camera"])
assert close(angle(head, "neck"), rest["neck"]), "the head's action keys aren't the mainline's"

# --- An edit outside, off frame 0: put back, with a warning ---------------------------------------------------------------
doc, body, head, face, arm, hand, rest, main = scene()
go(7)
seen = oanim.wm.banner_report()[0]
find(arm).bone_set("upper", angle=rest["upper"] - 0.7)
go(7)
assert close(angle(arm, "upper"), rest["upper"]), ("an edit outside the action isn't kept", angle(arm, "upper"))
count, kind, title, message, hint = oanim.wm.banner_report()
assert count > seen and kind == "WARNING" and title == "Not in this action", (kind, title, message)
assert "Arm" in message and "\"Turn\"" in message and "Head's" in message, message
assert ops.anim.action_set(name="") == {'FINISHED'}
go(10)
assert close(angle(arm, "upper"), main["upper"]), ("its mainline keys are as they were", angle(arm, "upper"))
go(0)
assert close(angle(arm, "upper"), rest["upper"]), ("and its setup", angle(arm, "upper"))

# Recorded on the frame it was made on (a save records the edits shown), it is put back there and then, not only
# dropped once another frame is shown.
doc, body, head, face, arm, hand, rest, main = scene()
go(7)
find(arm).bone_set("upper", angle=rest["upper"] - 0.7)
assert ops.wm.save_copy(filepath=os.path.join(tempfile.mkdtemp(), "put_back.oanim")) == {'FINISHED'}
assert close(angle(arm, "upper"), rest["upper"]), ("an edit outside the action is put back at once", angle(arm, "upper"))

# An edit inside the action is kept and keyed, with no warning.
doc, body, head, face, arm, hand, rest, main = scene()
go(7)
seen = oanim.wm.banner_report()[0]
find(head).bone_set("neck", angle=rest["neck"] - 0.2)
go(7)
assert close(angle(head, "neck"), rest["neck"] - 0.2), angle(head, "neck")
assert oanim.wm.banner_report()[0] == seen, oanim.wm.banner_report()

# --- On frame 0, the shared setup, an edit outside is kept ------------------------------------------------------------
doc, body, head, face, arm, hand, rest, main = scene()
go(0)
seen = oanim.wm.banner_report()[0]
find(arm).bone_set("upper", angle=rest["upper"] + 0.3)
go(0)
assert close(angle(arm, "upper"), rest["upper"] + 0.3), ("the setup can be edited in an action", angle(arm, "upper"))
assert oanim.wm.banner_report()[0] == seen, oanim.wm.banner_report()
go(10)
assert close(angle(arm, "upper"), rest["upper"] + 0.3), ("held at its new setup", angle(arm, "upper"))
assert ops.anim.action_set(name="") == {'FINISHED'}
go(10)
assert close(angle(arm, "upper"), main["upper"] + 0.3), ("its mainline moves with its setup", angle(arm, "upper"))

# --- ] and [ and a switch child's Duplicate leave a switch outside the open action alone ----------------------------------
def switch_outside():
    import oanim
    ops, L = oanim.ops, oanim.data.layers
    def byname(n): return next(x for x in L.all() if x.name == n)
    ops.wm.read_homefile(confirmed="1")
    d = oanim.data.document; d.auto_key = True; d.frame_current = 0
    L.active.name = "A"; L.active.add_curve([(0.0, 0.0), (1.0, 0.0)])
    for n in ("B", "C"):
        ops.layer.new(); L.active.name = n; L.active.add_curve([(0.0, 0.0), (1.0, 1.0)])
    for l in L.all(): l.select = l.name in ("A", "B", "C")
    assert ops.layer.wrap_in_switch() == {'FINISHED'}
    L.active.name = "SW"
    for l in L.all(): l.select = False
    ops.layer.new_bone(); rig = L.active
    assert ops.layer.move_to_group(group="0") == {'FINISHED'}
    rig = next(l for l in L.all() if l.type == "BONE"); L.active = rig
    ops.armature.bone_add(name="arm", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
    assert byname("SW").parent is None and rig.parent is None
    assert ops.anim.action_new(name="wave", layer=str(rig.id)) == {'FINISHED'}
    d.frame_current = 5
    L.active = byname("SW")
    set_r = ops.layer.switch_set(layer="SW", child="B")
    before = [k["frame"] for k in byname("SW").keyframes("switch")]
    r = ops.layer.switch_next()
    after = [k["frame"] for k in byname("SW").keyframes("switch")]
    assert after == before, (f"in action 'wave' on frame 5, Switch Set on the outside switch -> {set_r}, but switch_next -> {r} "
                             f"keyed its mainline: switch keys {before} -> {after}")
    r = ops.layer.switch_duplicate(child="B")
    after = [k["frame"] for k in byname("SW").keyframes("switch")]
    assert r == {'CANCELLED'} and after == before, ("Duplicate picks and keys the copy here", r, before, after)


switch_outside()

# --- Motion path edits leave a layer outside the open action alone --------------------------------------------------------
def paths_outside():
    import oanim
    ops, L = oanim.ops, oanim.data.layers
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document; doc.auto_key = True; doc.frame_current = 0
    outside = L.active; outside.name = "Outside"
    ops.layer.new_bone(); rig = L.active
    ops.armature.bone_add(name="arm", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
    doc.frame_current = 10; L.active = outside; outside.location_x = 3.0; doc.frame_current = 0
    L.active = rig
    assert ops.anim.action_new(name="wave") == {'FINISHED'} and doc.action == "wave"
    before = [k["frame"] for k in outside.keyframes("position")]
    doc.frame_current = 5; L.active = outside
    assert ops.anim.keyframe_insert() == {'CANCELLED'}, "I is refused here"
    r = ops.anim.motion_path_key_add(frame="5", type="KEYFRAME", layer=str(outside.id))
    after = [k["frame"] for k in outside.keyframes("position")]
    assert after == before, f"motion_path_key_add -> {r}: the outside layer's mainline keys went {before} -> {after} in action 'wave'"
    import oanim, json
    ops, L = oanim.ops, oanim.data.layers
    def scene():
        ops.wm.read_homefile(confirmed="1")
        doc = oanim.data.document; doc.auto_key = True; doc.frame_current = 0
        outside = L.active; outside.name = "Outside"
        ops.layer.new_bone(); rig = L.active
        ops.armature.bone_add(name="arm", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
        L.active = outside
        for f, x, y in ((10, 3.0, 0.0), (20, 3.0, 2.0)):
            doc.frame_current = f; outside.location_x = x; outside.location_y = y
        doc.frame_current = 0
        L.active = rig
        assert ops.anim.action_new(name="wave") == {'FINISHED'}
        L.active = outside; doc.frame_current = 12
        return doc, outside
    def keys(l): return json.dumps(l.keyframes("position"), sort_keys=True, default=str)
    tries = {
     "key_interp": lambda o: ops.anim.motion_path_key_interp(frame="10", interp="EASE_IN", layer=str(o.id)),
     "slide": lambda o: ops.anim.motion_path_slide(frame="15", progress="0.2", layer=str(o.id)),
     "control_add": lambda o: ops.anim.motion_path_control_add(frame="15", layer=str(o.id)),
     "key_to_control": lambda o: ops.anim.motion_path_key_to_control(frame="10", layer=str(o.id)),
     "stretch_reset": lambda o: ops.anim.motion_path_stretch_reset(frame="15", layer=str(o.id)),
     "timing_point_add": lambda o: ops.anim.timing_point_add(frame="15", x="0.6", y="0.8", layer=str(o.id)),
     "use_handles": lambda o: (ops.anim.motion_path_select(frame="10", layer=str(o.id)), ops.anim.motion_path_use_handles(on="1"))[1],
    }
    bad = []
    for n, fn in tries.items():
        doc, o = scene()
        k0 = keys(o)
        try: r = fn(o)
        except Exception as e: r = f"raised {e}"
        k1 = keys(o)
        print(n, r, "CHANGED" if k0 != k1 else "same", flush=True)
        if k0 != k1: bad.append(n)
    assert not bad, ("path edits changed an outside layer's mainline keys in an action", bad)


paths_outside()

# --- Deleting the bone group whose action is open goes back to the mainline -----------------------------------------------
def owner_deleted():
    import oanim
    ops, L = oanim.ops, oanim.data.layers
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document; doc.auto_key = True; doc.frame_current = 0
    other = L.active; other.name = "Other"
    ops.layer.new_bone(); rig = L.active; rig.name = "Rig"
    ops.armature.bone_add(name="arm", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
    assert ops.anim.action_new(name="wave", layer=str(rig.id)) == {'FINISHED'} and doc.action == "wave"
    for l in L.all(): l.select = False
    L.active = rig; rig.select = True
    assert ops.layer.delete() == {'FINISHED'}
    print("after delete: doc.action =", repr(doc.action), [l.name for l in L.all()])
    other = next(l for l in L.all() if l.name == "Other")
    L.active = other
    doc.frame_current = 5
    other.location_x = 2.0
    doc.frame_current = 6; doc.frame_current = 5
    x = next(l for l in L.all() if l.name == "Other").location_x
    keys = [k["frame"] for k in other.keyframes("position")]
    r = ops.anim.keyframe_insert()
    assert abs(x - 2.0) < 1e-6 and 5 in keys, \
        f"Rig (owner of open action 'wave') deleted, doc.action={doc.action!r}: Other moved to x=2 on frame 5 shows x={x}, keys {keys}; I -> {r}"


owner_deleted()

# --- Dynamics: layers outside the open action held still through the simulation -------------------------------------------
def dynamics_outside():
    import math
    import oanim
    ops, L = oanim.ops, oanim.data.layers
    def D(): return oanim.data.document
    def find(l): return next(x for x in L.all() if x.id == l.id)
    def go(f): D().frame_current = f + 1; D().frame_current = f
    def group(name, parent=None):
        ops.layer.new_bone(); g = L.active; g.name = name
        if parent is not None: assert ops.layer.move_to_group(group=str(parent.id)) == {'FINISHED'}
        return find(g)
    def bone(rig, name, h, t, parent=""):
        L.active = find(rig); ops.armature.select_none()
        assert ops.armature.bone_add(name=name, head_x=str(h[0]), head_y=str(h[1]), tail_x=str(t[0]), tail_y=str(t[1]), parent=parent) == {'FINISHED'}
    def tip(rig, name):
        p = find(rig).bone_pose(name); return tuple(find(rig).to_document(p[2:]))
    def scene(case):
        ops.wm.read_homefile(confirmed="1"); d = D(); d.auto_key = True; d.auto_freeze_keys = False; d.frame_current = 0
        outer = group("Outer"); bone(outer, "body", (0, 0), (1, 0)); bone(outer, "tail", (1, 0), (2, 0), "body")
        inner = group("Inner", outer); bone(inner, "neck", (0, 1), (0, 2)); bone(inner, "hair", (0, 2), (0, 3), "neck")
        L.active = find(outer); find(outer).select_bone("tail")
        assert ops.armature.constraint_add(type="DYNAMICS", bone="tail") == {'FINISHED'}
        L.active = find(inner); find(inner).select_bone("hair")
        assert ops.armature.constraint_add(type="DYNAMICS", bone="hair") == {'FINISHED'}
        for f, a in ((4, 0.0), (8, 1.2), (12, -1.0), (16, 0.0)):   # the mainline
            d.frame_current = f
            if case == "a": find(outer).bone_set("body", angle=a)
            else: find(outer).location_x = a * 3
            go(f)
        go(0); rest = tip(outer, "tail") if case == "a" else tip(inner, "hair")
        L.active = find(inner)
        assert ops.anim.action_new(name="Nod", layer=str(find(inner).id)) == {'FINISHED'}
        go(10)
        return rest, (tip(outer, "tail") if case == "a" else tip(inner, "hair")), find(outer)
    bad = []
    rest, now, outer = scene("a")
    if math.dist(rest, now) > 1e-3:
        bad.append(f"(a) in Nod on frame 10 Outer's body is held (angle {next(b for b in outer.bones if b['name']=='body')['angle']:.3f}) "
                   f"but its dynamic tail's tip is at {tuple(round(x,3) for x in now)}, setup {tuple(round(x,3) for x in rest)}")
    rest, now, outer = scene("b")
    if math.dist(rest, now) > 1e-3:
        bad.append(f"(b) in Nod on frame 10 Outer's layer is held (x {outer.location_x:.3f}) but Inner's dynamic hair's tip is at "
                   f"{tuple(round(x,3) for x in now)}, setup {tuple(round(x,3) for x in rest)}")
    assert not bad, "; ".join(bad)


dynamics_outside()

# --- Ungroup of the bone group whose action is open goes back to the mainline, its keys where they belong -----------------
def ungroup_owner():
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.auto_key = True
    doc.frame_current = 0
    ops.layer.new_bone()
    rig = oanim.data.layers.active
    rig.name = "Rig"
    ops.armature.bone_add(name="arm", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
    ops.layer.new()
    kid = oanim.data.layers.active
    kid.name = "Kid"
    kid.add_curve([(0.0, 0.0), (1.0, 0.0)])
    assert ops.layer.move_to_group(group=str(rig.id)) == {'FINISHED'}

    def named(n):
        return next(l for l in oanim.data.layers.all() if l.name == n)

    oanim.data.layers.active = named("Kid")
    doc.frame_current = 10
    named("Kid").location_x = 1.0
    doc.frame_current = 0
    assert ops.anim.action_new(name="wave", layer=str(rig.id)) == {'FINISHED'}
    oanim.data.layers.active = named("Kid")
    doc.frame_current = 5
    named("Kid").location_x = 3.0
    doc.frame_current = 6
    doc.frame_current = 0
    for l in oanim.data.layers.all():
        l.select = False
    oanim.data.layers.active = named("Rig")
    named("Rig").select = True
    assert ops.layer.ungroup() == {'FINISHED'}
    assert doc.action == "", ("an action left open with no bone group", doc.action)
    frames = [k["frame"] for k in named("Kid").keyframes("position")]
    assert frames == [0, 10], ("the action's key left on the mainline", frames)


ungroup_owner()

# --- A path key added with no layer named leaves a layer outside the open action alone ------------------------------------
def path_key_implicit():
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.auto_key = True
    doc.frame_current = 0
    out = oanim.data.layers.active
    out.name = "Outside"
    doc.frame_current = 10
    out.location_x = 3.0
    doc.frame_current = 0
    ops.layer.new_bone()
    ops.armature.bone_add(name="arm", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
    assert ops.anim.action_new(name="wave") == {'FINISHED'}
    out = next(l for l in oanim.data.layers.all() if l.name == "Outside")
    oanim.data.layers.active = out
    doc.frame_current = 5
    r = ops.anim.motion_path_key_add(frame="5", type="KEYFRAME")
    frames = [k["frame"] for k in out.keyframes("position")]
    assert r == {'CANCELLED'} and frames == [0, 10], ("a path key on the outside layer's mainline", r, frames)


path_key_implicit()

print("action outside hold: ok")
