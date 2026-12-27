"""What is copied and named by an id finds what has its name where it is pasted: a switch's keys on another switch, Draw
Order's and an IK End's Pinned To's in another file, poses on drawings made in another order there, a drawing's point keys
on one of the same name drawn afresh, and pasted bones' custom shape and Limit to Shape.

Run with:  OpenAnimate --background --python tests/test_copied_to_other_file.py
"""

import json
import pathlib
import tempfile
import zipfile

import oanim

ops, layers = oanim.ops, oanim.data.layers
doc = oanim.data.document
DONE = {"FINISHED"}
folder = pathlib.Path(tempfile.mkdtemp(prefix="oanim_other_file_"))


def new():
    global doc
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc = oanim.data.document
    doc.auto_key = True


def named(name, inside=None):
    return next(l for l in layers.all() if l.name == name and (inside is None or (l.parent and l.parent.id == inside)))


def only(*picked):
    ids = [l.id for l in picked]
    for l in layers.all():
        l.selected = l.id in ids
    layers.active = picked[0]
    for l in layers.all():
        l.selected = l.id in ids


def square(x, y, size):
    return [(x, y), (x + size, y), (x + size, y + size), (x, y + size)]


def draw(name, at=(0.0, 0.0), size=0.5):
    ops.layer.select_none()
    assert ops.layer.new() == DONE
    layer = layers.active
    layer.name = name
    layer.add_curve(square(*at, size), closed=True, fill=True)
    return layer


def saved():
    path = str(folder / "copy.oanim")
    assert ops.wm.save_copy(filepath=path) == DONE
    with zipfile.ZipFile(path) as z:
        return json.loads(z.read("document.json"))["document"]


def saved_layer(name, among=None):
    for l in saved()["layers"] if among is None else among:
        found = l if l["name"] == name else saved_layer(name, l.get("children", []))
        if found:
            return found
    return None


def copy_all_keys():
    doc.frame_current = 0
    ops.anim.keys_deselect_all()
    ops.anim.keys_select_all()
    assert ops.anim.keys_copy() == DONE


# --- A switch's keys: on a duplicate of it, and with the whole timeline in another file


def switch(names):
    ops.layer.select_none()
    assert ops.layer.new_switch() == DONE
    layers.active.name = "Mouth"
    group = layers.active.id
    for name in names:
        only(next(l for l in layers.all() if l.id == group))
        child = draw_in(name, group)
        assert child.parent and child.parent.id == group
    return group


def draw_in(name, group):
    layer = draw(name)
    if layer.parent is None or layer.parent.id != group:
        assert ops.layer.move_to_group(group=str(group)) == DONE
    return named(name, group)


def shown(group, frames):
    out = []
    for frame in frames:
        doc.frame_current = frame
        out.append(next(l for l in layers.all() if l.id == group).switch_active)
    doc.frame_current = 0
    return out


def talking():
    new()
    group = switch(["Smile", "Open", "Shut"])
    for frame, name in ((0, "Smile"), (5, "Open"), (10, "Shut"), (15, "Open")):
        doc.frame_current = frame
        assert ops.layer.switch_set(layer=str(group), child=name) == DONE
    doc.frame_current = 0
    return group


first = talking()
said = shown(first, (0, 5, 10, 15))
assert said == ["Smile", "Open", "Shut", "Open"], said
only(next(l for l in layers.all() if l.id == first))
copy_all_keys()
only(next(l for l in layers.all() if l.id == first))
assert ops.layer.duplicate() == DONE
second = layers.active.id
ops.anim.keys_deselect_all()
ops.anim.keys_select_all()
ops.anim.keys_delete()
assert shown(second, (0, 5, 10, 15)) != said
doc.frame_current = 5
assert ops.anim.keys_paste() == DONE
assert shown(second, (5, 10, 15, 20)) == said, shown(second, (5, 10, 15, 20))

talking()
assert ops.anim.timeline_copy() == DONE
new()
draw("Before")
draw("And before")
other = switch(["Shut", "Smile", "Open"])
assert ops.anim.timeline_paste() == DONE
assert shown(other, (0, 5, 10, 15))[1:] == said[1:], shown(other, (0, 5, 10, 15))

# A drawing the other switch hasn't: its key is left out, the others paste
talking()
assert ops.anim.timeline_copy() == DONE
new()
draw("Before")
other = switch(["Smile", "Open"])
assert ops.anim.timeline_paste() == DONE
frames = [k["frame"] for k in named("Mouth").keyframes("switch")]
assert 5 in frames and 15 in frames and 10 not in frames, frames


# --- Draw Order's keys in another file: behind the layer of the same name


def order_target():
    value = saved_layer("Arm")["draw_order_keys"][-1]["value"]
    return value < 0, next(l.name for l in layers.all() if l.id == abs(int(value)))


new()
for name in ("Arm", "Head", "Hat"):
    draw(name)
only(named("Arm"))
doc.frame_current = 10
assert ops.layer.draw_order_set(mode="BEHIND", target=str(named("Head").id)) == DONE
assert order_target() == (True, "Head")
copy_all_keys()
new()
for name in ("X", "Hat", "Head", "Arm"):
    draw(name)
only(named("Arm"))
doc.frame_current = 5
assert ops.anim.keys_paste() == DONE
assert order_target() == (True, "Head"), order_target()


# --- An IK End pinned to a bone, in another file whose bones were made in another order


def rig(bones):
    new()
    ops.layer.select_none()
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Rig"
    for name, head, tail, parent in bones:
        assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]),
                                     tail_y=str(tail[1]), parent=parent) == DONE
        ops.armature.select_none()
    return layers.active


LEG = (("Thigh", (0.0, 0.0), (0.0, -0.5), ""), ("Shin", (0.0, -0.5), (0.1, -1.0), "Thigh"))
BOX = (("Box", (1.0, -1.0), (1.4, -1.0), ""),)


def pinned_to():
    bones = saved_layer("Rig")["bones"]
    end = next(c for b in bones if b["name"] == "Shin" for c in b["constraints"] if "pin_keys" in c)
    return [next((b["name"] for b in bones if b["id"] == int(k["value"])), None) for k in end["pin_keys"]]


legs = rig(LEG + BOX)
legs.select_bone("Shin")
assert ops.armature.constraint_add(type="IK_END", bone="Shin") == DONE
doc.frame_current = 10
assert ops.armature.ik_pin_set(bone="Shin", type="IK_END", to="Box") == DONE
was = pinned_to()
assert was[-1] == "Box", was
copy_all_keys()
legs = rig(BOX + (("Lid", (1.0, -0.8), (1.4, -0.8), ""),) + LEG)
legs.select_bone("Shin")
assert ops.armature.constraint_add(type="IK_END", bone="Shin") == DONE
doc.frame_current = 10
assert ops.anim.keys_paste() == DONE
assert pinned_to()[-1] == "Box", pinned_to()


# --- Point keys onto a drawing of the same name in another file, drawn there a second time (its points other ids)


def corner(frame):
    doc.frame_current = frame
    x, y = named("Leaf").points[0][:2]
    return round(x, 4), round(y, 4)


new()
draw("Leaf")
doc.frame_current = 10
named("Leaf").set_point(0, (-1.0, -1.0))
doc.frame_current = 20
named("Leaf").set_point(0, (1.0, -1.0))
only(named("Leaf"))
copy_all_keys()
new()
leaf = draw("Leaf")
ops.mesh.select_all()
assert ops.mesh.delete() == DONE
named("Leaf").add_curve(square(0.0, 0.0, 0.5), closed=True, fill=True)
only(named("Leaf"))
doc.frame_current = 0
doc.frame_current = 10
ops.anim.keys_paste()
assert corner(30) == (1.0, -1.0), corner(30)
# In its own file a point deleted since takes none
new()
draw("Leaf")
doc.frame_current = 10
named("Leaf").set_point(0, (-1.0, -1.0))
only(named("Leaf"))
copy_all_keys()
ops.mesh.select_all()
assert ops.mesh.delete() == DONE
named("Leaf").add_curve(square(0.0, 0.0, 0.5), closed=True, fill=True)
only(named("Leaf"))
doc.frame_current = 10
ops.anim.keys_paste()
assert corner(20) == (0.0, 0.0), corner(20)


# --- A pose of two drawings in another file that has them the other way round


def hands(names):
    new()
    for name in names:
        draw(name)
    doc.frame_current = 10


def picked():
    only(named("Arm"), named("Hand"))
    for name in ("Arm", "Hand"):
        named(name).select_points([0, 1, 2, 3])


def pose():
    return {n: tuple(round(v, 3) for v in named(n).points[0][:2]) for n in ("Arm", "Hand")}


hands(["Arm", "Hand"])
named("Arm").set_point(0, (-1.0, 0.0))
named("Hand").set_point(0, (0.0, -2.0))
picked()
held = pose()
assert ops.pose.copy() == DONE
for order in (["Arm", "Hand"], ["Hand", "Arm"]):
    hands(order)
    picked()
    assert ops.pose.paste() == DONE
    assert pose() == held, (order, pose())

# And of two bone layers in one, each with a bone of the same name


def two_rigs(names):
    new()
    ops.layer.select_none()
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Body"
    body = layers.active.id
    assert ops.armature.bone_add(name="Root", head_x="0", head_y="0", tail_x="0", tail_y="0.3") == DONE
    for name in names:
        only(next(l for l in layers.all() if l.id == body))
        assert ops.layer.new_bone() == DONE
        layers.active.name = name
        if layers.active.parent is None or layers.active.parent.id != body:
            assert ops.layer.move_to_group(group=str(body)) == DONE
        only(named(name))
        assert ops.armature.bone_add(name="Joint", head_x="0", head_y="0", tail_x="0.5", tail_y="0") == DONE
    doc.frame_current = 10


def turned(name):
    return round(next(b["angle"] for b in named(name).bones if b["name"] == "Joint"), 3)


two_rigs(["Left", "Right"])
named("Left").bone_set("Joint", angle=0.7)
only(named("Left"))
named("Left").select_bone("Joint")
assert ops.pose.copy() == DONE
two_rigs(["Right", "Left"])
only(named("Body"))
assert ops.pose.paste() == DONE
assert (turned("Left"), turned("Right")) == (0.7, 0.0), (turned("Left"), turned("Right"))


# --- Bones in another file: their custom shape and the drawing they are kept in, by name; none of the name, none


def eye(names):
    new()
    for name in names:
        draw(name, *(((-1.0, -1.0), 2.0) if name == "White" else ((3.0, 3.0), 0.5)))
    ops.layer.select_none()
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Rig"
    return layers.active


def names_of():
    bone = next(b for b in saved_layer("Rig")["bones"] if b["name"] == "Pupil")
    by_id = {l.id: l.name for l in layers.all()}
    return (by_id.get(bone.get("shape_layer", 0)),
            [by_id.get(c.get("shape_layer", 0)) for c in bone["constraints"]])


rig_layer = eye(["White", "Dot", "Hat"])
assert ops.armature.bone_add(name="Pupil", head_x="0", head_y="0", tail_x="0.2", tail_y="0") == DONE
assert ops.armature.constraint_add(type="LIMIT_SHAPE", bone="Pupil") == DONE
rig_layer.bone_constraint_set("Pupil", 0, shape_layer="White", fit="CENTER")
rig_layer.bone_set("Pupil", shape="CUSTOM", shape_layer="Dot")
rig_layer.select_bone("Pupil")
assert names_of() == ("Dot", ["White"]), names_of()
assert ops.armature.copy() == DONE
eye(["Hat", "White", "Dot"])
assert ops.armature.paste() == DONE
assert names_of() == ("Dot", ["White"]), names_of()
eye(["Hat", "Feather", "White"])
assert ops.armature.paste() == DONE
assert names_of() == (None, ["White"]), names_of()

print("copied to another file: ok")
