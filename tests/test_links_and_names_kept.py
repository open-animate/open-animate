"""What layers are tied by goes on working: a 2-Way Linked property's keys kept where the link plays them, a driven bone
turned at rest, a pose kept in the file and a point group's modifier after a rename, a separated piece's driver, a drawing
in a frame group not grouped away, a copied switch's picks, colours pushed to an original, a base pasted with what is
clipped to it.

Run with:  OpenAnimate --background --python tests/test_links_and_names_kept.py
"""

import json
import math
import os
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


def reopen():
    path = os.path.join(DIR, "again.oanim")
    assert ops.wm.save_copy(filepath=path) == FIN and ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN


def go(frame):
    doc.frame_current = frame


def box(x, y, w=1.0):
    return [(x, y), (x + w, y), (x + w, y + w), (x, y + w)]


def drawing(name, x=0, y=0):
    assert ops.layer.new() == FIN
    layers.active.name = name
    layers.active.add_curve(box(x, y), closed=True, fill=True)
    return layers[name]


def only(*picked):
    for layer in layers.all():
        layer.selected = False
    layers.active = picked[0]
    for layer in picked:
        layer.selected = True


def link(target, path, source, source_path, expression="var", component=None, two_way=True):
    extra = {} if component is None else {"component": str(component)}
    args = {"layer": str(target.id), "path": path, **extra}
    var = {"name": "var", "layer": source.id, "path": source_path, "component": -1 if component is None else component}
    assert ops.anim.driver_add(vars=json.dumps([var]), expression=expression, **args) == FIN
    if two_way:
        assert ops.anim.driver_two_way(keep="SOURCE", **args) == FIN


def bone(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]),
                                 tail_y=repr(tail[1]), parent=parent) == FIN
    ops.armature.select_none()


def get(name):
    return next(b for b in layers["Rig"].bones if b["name"] == name)


# --- A 2-Way Linked property keyed on its driven side: the key holds, on the side the link plays -------------------------
for how in ("insert", "toggle", "row"):
    fresh()
    dial, head = drawing("Dial"), drawing("Head", 2)
    for frame, turn in ((10, 40), (20, -20)):
        go(frame)
        dial.rotation = turn
    go(0)
    link(head, "rotation", dial, "rotation")
    only(head)
    go(15)
    was = head.rotation
    assert was != 0 and head.field_state("rotation")[0] == "ANIMATED"
    if how == "insert":
        assert ops.anim.keyframe_insert() == FIN
    elif how == "toggle":
        assert ops.anim.keyframe_toggle(paths="rotation", layer=str(head.id)) == FIN
    else:
        assert ops.anim.keys_insert(frame="15", layers=str(head.id), path="rotation") == FIN
    assert 15 in [k["frame"] for k in dial.keyframes("rotation")], how
    assert not [k for k in head.keyframes("rotation") if k["frame"] != 0], how
    assert head.field_state("rotation")[0] == "KEYED"
    go(20)
    dial.rotation = 80
    go(15)
    assert abs(head.rotation - was) < 1e-3, (how, was, head.rotation)
    if how == "toggle":
        assert ops.anim.keyframe_toggle(paths="rotation", layer=str(head.id)) == FIN
        assert 15 not in [k["frame"] for k in dial.keyframes("rotation")]

# --- And while an action moves the side the link plays, what the action adds stays the action's: neither side jumps ----------
for own_keys in (False, True):
    for how in ("insert", "driven", "position"):
        fresh()
        ops.layer.select_none()
        assert ops.layer.new_bone() == FIN
        layers.active.name = "Rig"
        bone("Lead", (0, 0), (1, 0))
        bone("Copy", (0, -2), (1, -2))
        bone("Knob", (3, 2), (3.3, 2))
        rig = layers.active = layers["Rig"]
        ops.armature.select_none()
        rig.select_bone("Knob")
        assert ops.armature.bone_convert(type="CONTROLLER_2D") == FIN
        assert ops.armature.controller_action_new(side="RIGHT") == FIN
        go(10)
        rig.bone_set("Lead", angle=0.5, position=(0.4, 0.3))
        go(9)
        assert ops.anim.action_set(name="") == FIN
        go(0)
        link(rig, 'bones["Copy"].angle', rig, 'bones["Lead"].angle')
        for part in (0, 1):
            source = json.dumps([{"name": "var", "layer": rig.id, "path": 'bones["Lead"].position', "component": part}])
            where = dict(layer=str(rig.id), path='bones["Copy"].position', component=str(part))
            assert ops.anim.driver_add(vars=source, expression="var", **where) == FIN
            assert ops.anim.driver_two_way(keep="SOURCE", **where) == FIN
        if own_keys:
            for frame, turn in ((5, 0.2), (20, -0.3)):
                go(frame)
                rig.bone_set("Lead", angle=turn, position=(turn, 0.1))
        go(10)
        rig.bone_set("Knob", knob=(24, 0))
        go(0)
        go(10)
        shown = lambda: [n for b in ("Lead", "Copy") for n in (get(b)["angle"], *get(b)["position"])]
        was = shown()
        assert abs(was[0]) > 0.3 and abs(was[3] - was[0]) < 1e-3, was
        rig.select_bone("Lead")
        if how == "insert":
            assert ops.anim.keyframe_insert() == FIN
        else:
            path = 'bones["Copy"].%s' % ("angle" if how == "driven" else "position")
            assert ops.anim.keys_insert(frame="10", layers=str(rig.id), path=path) == FIN
        go(9)
        go(10)
        assert max(abs(a - b) for a, b in zip(was, shown())) < 1e-3, (own_keys, how, was, shown())
        keyed = "angle" if how != "position" else "position"
        assert 10 in [k["frame"] for k in rig.keyframes('bones["Lead"].%s' % keyed)], (own_keys, how)

# --- A driven or linked bone turned on frame 0 turns ------------------------------------------------------------------------
for two_way in (False, True):
    fresh()
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    bone("Left", (0.2, 0), (0.8, 0.2))
    bone("Right", (-0.2, 0), (-0.8, 0.2))
    rig = layers["Rig"]
    link(rig, 'bones["Right"].angle', rig, 'bones["Left"].angle', "var*-1", two_way=two_way)
    go(3)
    go(0)
    layers.active = rig
    rig.select_bone("Right")
    was = get("Right")["angle"]
    assert ops.armature.rotate(angle="30") == FIN
    go(2)
    go(0)
    assert abs(get("Right")["angle"] - was - math.radians(30)) < 1e-3, (two_way, was, get("Right")["angle"])

# --- Linked opacities: one lowered past what the other can give stays in range, the same once opened again ----------------
fresh()
a, b = drawing("A"), drawing("B", 2)
link(b, "opacity", a, "opacity", "var*0.5")
b.opacity = 0.3
go(5)
go(0)
was = a.opacity, b.opacity
assert was[0] >= 0, was
reopen()
assert abs(layers["A"].opacity - was[0]) < 1e-4 and abs(layers["B"].opacity - was[1]) < 1e-4, was

# --- A pose kept in the file follows its bones' names ------------------------------------------------------------------------
fresh()
ops.layer.select_none()
assert ops.layer.new_bone() == FIN
layers.active.name = "Rig"
bone("Low", (0, 0), (0, 1))
bone("High", (0, 1), (0, 2), "Low")
go(10)
layers["Rig"].bone_set("High", angle=0.5)
layers["Rig"].select_bone("High")
assert ops.poselib.pose_new(name="Bent") == FIN
path = os.path.join(DIR, "again.oanim")
reopen()
import zipfile
pose = json.loads(zipfile.ZipFile(path).read("document.json"))["document"]["poses"][0]["id"]
layers["Rig"].bone_set("High", name="Spine")
go(20)
layers["Rig"].bone_set("Spine", angle=0.0)
reopen()
go(20)
assert ops.poselib.apply(pose=str(pose)) == FIN
assert abs(get("Spine")["angle"] - 0.5) < 1e-3, get("Spine")["angle"]

# --- A point group renamed: the modifier it limits still finds it -------------------------------------------------------------
fresh()
art = drawing("Art")
art.select_points([0, 1])
assert ops.mesh.point_group_add(name="Corners") == FIN and ops.mesh.point_group_assign() == FIN
assert ops.object.modifier_add(type="BEVEL") == FIN
art.modifier_set(0, amount=0.2, limit="GROUP", group="Corners")
was = len(art.evaluated()[0])
assert was > 4
assert ops.mesh.point_group_set(index="0", name="Edges") == FIN
assert art.modifiers[0]["group"] == "Edges" and len(art.evaluated()[0]) == was
# Resample's group too, and the modifiers of a live copy's own, which has the drawing's groups; a layer of its own with a group
# of the name keeps it.
for kind, settings in (("RESAMPLE", {}), ("BEVEL", {"amount": 0.2, "limit": "GROUP"})):
    for where in ("its own", "a copy's", "a copy's copy's"):
        fresh()
        art = drawing("Art")
        art.select_points([0, 1])
        assert ops.mesh.point_group_add(name="Corners") == FIN and ops.mesh.point_group_assign() == FIN
        other = drawing("Other")
        other.select_points([0, 1])
        assert ops.mesh.point_group_add(name="Corners") == FIN and ops.mesh.point_group_assign() == FIN
        assert ops.object.modifier_add(type=kind) == FIN
        other.modifier_set(0, group="Corners", **settings)
        ops.layer.select_none()
        layers.active = held = art
        for _ in range({"its own": 0, "a copy's": 1, "a copy's copy's": 2}[where]):
            assert ops.layer.make_reference() == FIN and ops.layer.reference_set(match_original="0") == FIN
            held = layers.active
        assert ops.object.modifier_add(type=kind) == FIN
        held.modifier_set(0, group="Corners", **settings)
        was = len(held.evaluated()[0])
        assert was > 4, (kind, where, was)
        ops.layer.select_none()
        layers.active = art
        assert ops.mesh.point_group_set(index="0", name="Edges") == FIN
        assert held.modifiers[0]["group"] == "Edges" and len(held.evaluated()[0]) == was, (kind, where, held.modifiers[0])
        assert other.modifiers[0]["group"] == "Corners", (kind, where)

# --- Separate: the piece moves on as the layer it came from does ----------------------------------------------------------------
fresh()
art = drawing("Art")
art.add_curve(box(2, 0), closed=True, fill=True)
assert ops.anim.driver_add(layer=str(art.id), path="position", component="1", expression="frame/10") == FIN
reopen()
layers.active = art = layers["Art"]
had = {layer.id for layer in layers.all()}
art.select_points([4, 5, 6, 7])
assert ops.mesh.separate() == FIN
piece = next(layer for layer in layers.all() if layer.id not in had)
go(20)
assert abs(art.location_y - 2) < 1e-3 and abs(piece.location_y - art.location_y) < 1e-3, piece.location_y

# --- A drawing of a frame-by-frame group moved, turned or faded by it isn't grouped away from it -----------------------------
for op in (ops.layer.group, ops.layer.wrap_in_switch):
    fresh()
    assert ops.layer.new_fbf_group() == FIN
    layers.active.name = "Frames"
    for name in ("Line", "Paint"):
        layers.active = layers["Frames"]
        assert ops.layer.new_fbf_vector() == FIN
        layers.active.name = name
        if layers[name].parent is None:
            assert ops.layer.move_to_group(group=str(layers["Frames"].id)) == FIN
        layers[name].add_curve(box(0, 0), closed=True, fill=True)
    layers["Frames"].location_x = 2.0
    reopen()
    was = layers["Line"].shown()[0]
    only(layers["Line"])
    assert op() == NO
    assert layers["Line"].shown()[0] == was and layers["Line"].parent.name == "Frames"

# --- Break Reference on a drawing in a copied switch: the switch still shows it ----------------------------------------------
fresh()
assert ops.layer.new_group() == FIN
layers.active.name = "Mouths"
assert ops.layer.new_switch() == FIN
layers.active.name = "Mouth"
assert ops.layer.move_to_group(group=str(layers["Mouths"].id)) == FIN
for i, name in enumerate("AB"):
    layers.active = layers["Mouth"]
    drawing(name, i)
    assert ops.layer.move_to_group(group=str(layers["Mouth"].id)) == FIN
for frame, name in ((0, "A"), (5, "B"), (10, "A")):
    go(frame)
    assert ops.layer.switch_set(child=name, layer=str(layers["Mouth"].id)) == FIN
go(0)
only(layers["Mouths"])
assert ops.layer.make_reference() == FIN
copy = layers.active.children[0]


def picks():
    out = []
    for frame in (0, 5, 10):
        go(frame)
        out.append(copy.switch_active)
    go(0)
    return out


was = picks()
only(next(c for c in copy.children if c.name == "A"))
assert ops.layer.break_reference() == FIN
assert picks() == was, (was, picks())

# --- Push to Original with several Recolors: each colour goes once -----------------------------------------------------------
fresh()
RED, GREEN, BLUE = (1.0, 0.0, 0.0, 1.0), (0.0, 1.0, 0.0, 1.0), (0.0, 0.0, 1.0, 1.0)
original = layers.active
for i, color in enumerate((RED, GREEN, BLUE)):
    original.add_curve(box(i * 2, 0), closed=True, fill=True)
    original.set_shape_style(i, fill=color)
only(original)
assert ops.layer.make_reference() == FIN
ref = layers.active
for a, b in ((RED, GREEN), (GREEN, BLUE)):
    assert ops.layer.reference_swap_color(**{"from": ",".join(map(str, a)), "to": ",".join(map(str, b)), "fill": "1"}) == FIN
fills = lambda: [tuple(round(v, 3) for v in ref.shape_style(i)["fill"]) for i in range(3)]
was = fills()
assert was == [GREEN, BLUE, BLUE], was
assert ops.layer.reference_apply() == FIN
go(0)
assert fills() == was, (was, fills())

# --- A base copied with the layer clipped to it: the pasted one is a base too, and what was there stays as it was ----------
for how in ("beside", "none picked", "deleted"):
    fresh()
    layers.active.name = "Skin"
    for name in ("White", "Iris"):
        drawing(name)
    only(layers["Iris"])
    assert ops.mask.clip_to_below(set="1") == FIN
    had = {layer.id for layer in layers.all()}
    only(layers["White"], layers["Iris"])
    assert ops.layer.copy() == FIN
    if how == "deleted":
        assert ops.layer.delete() == FIN
    elif how == "none picked":
        ops.layer.select_none()
    assert ops.layer.paste() == FIN
    order = [(layer.name[:4], layer.clip_to_below) for layer in layers.all()]
    pair = [("Iris", True), ("Whit", False)]
    assert order == (pair if how == "deleted" else pair * 2) + [("Skin", False)], (how, order)

# --- A bone's name emptied is refused: its own actions go by it, and belonged to no bone from then on -----------------------
fresh()
assert ops.layer.new_bone() == FIN
layers.active.name = "Rig"
assert ops.armature.bone_add(name="Fist", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="") == FIN
assert ops.anim.action_new(name="Fist", action_bone="1") == FIN
ops.anim.action_set(name="")
for name in ("", "  "):
    try:
        layers["Rig"].bone_set("Fist", name=name)
    except ValueError as why:
        assert "needs a name" in str(why), why
    else:
        raise AssertionError(("an empty name is taken", repr(name)))
assert [b["name"] for b in layers["Rig"].bones][-1] == "Fist"

print("links and names kept ok")
