"""Edits made with a bone group's action open keep to the right timeline, and commands that refuse change nothing.

- Group With Selection, Wrap in Switch, Wrap in Bone Group and Group as Frame by Frame move layers with the action put
  away: a layer from outside its bone group keeps its main timeline's keys there, none of them in the action.
- Add to Switch refuses, as Set Switch does, where the switch isn't in the action.
- An action's Frame, its setup below 0 under what an action bone adds, opens as it was saved.
- Parent to Bone with a chain that doesn't run on refuses before any layer changes, and Bone in Collection with no bone
  before it makes the collection.

Run with:  OpenAnimate --background --python tests/test_edits_in_action.py
"""

import json
import os
import tempfile
import zipfile

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
FIN, NO = {"FINISHED"}, {"CANCELLED"}
path = os.path.join(tempfile.mkdtemp(prefix="oanim_edits_in_action_"), "scene.oanim")


def saved():
    ops.wm.save_copy(filepath=path)
    return json.loads(zipfile.ZipFile(path).read("document.json"))["document"]


def named(name):
    return next(layer for layer in layers.all() if layer.name == name)


def pick(*names):
    layers.active = named(names[0])
    for layer in layers.all():
        layer.selected = layer.name in names


def rig(*bones):
    """A bone group "rig" with a drawing in it a bone, d0, d1..."""
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.auto_key = True
    ops.layer.new_bone()
    group = layers.active
    group.name = "rig"
    for y, chain in ((0, "a"), (2, "b")):
        for i in range(2):
            ops.armature.bone_add(name="%s%d" % (chain, i + 1), head_x=str(i), head_y=str(y), tail_x=str(i + 1),
                                  tail_y=str(y), parent="" if i == 0 else chain + "1")
        ops.armature.bone_relations_set(bone=chain + "2", connected="1")
    for i, bone in enumerate(bones):
        layers.active = group
        ops.layer.new()
        drawing = layers.active
        drawing.name = "d%d" % i
        drawing.add_curve([(0.1, 2.0 * i + 0.1), (1.9, 2.0 * i + 0.1), (1.9, 2.0 * i + 0.4)], closed=True, fill=True)
        if drawing.parent is None or drawing.parent.name != "rig":
            ops.layer.move_to_group(group=str(group.id))
        layers.active = named("d%d" % i)
        assert ops.layer.parent_bone_set(bone=bone) == FIN
    return named("rig")


def outside(name):
    """A drawing outside the rig."""
    ops.layer.new()
    layers.active.name = name
    if named(name).parent:
        ops.layer.move_to_group(group="0")
    return named(name)


def action(name):
    layers.active = named("rig")
    assert ops.anim.action_set(name=name, layer=str(named("rig").id)) == FIN


def places(name):
    at = []
    for frame in (0, 5, 10):
        doc.frame_current = frame
        at.append(round(named(name).location_x, 3))
    return at


# --- Grouped or wrapped with an action open --------------------------------------------------------------------------
for command in ("group", "wrap_in_switch", "wrap_in_bone_group"):
    rig("a1")
    outside("loose").add_curve([(4, 0), (5, 0), (5, 1)], closed=True, fill=True)
    doc.frame_current = 10
    named("loose").location_x = 3.0
    assert places("loose") == [0.0, 1.5, 3.0]
    doc.frame_current = 0
    layers.active = named("rig")
    assert ops.anim.action_new(name="wave") == FIN
    doc.frame_current = 10
    named("rig").bone_set("a1", angle=0.5)
    pick("d0", "loose")
    assert getattr(ops.layer, command)() == FIN
    assert named("loose").parent and named("loose").parent.name != "rig", command
    assert places("loose") == [0.0, 0.0, 0.0], (command, "none of its keys in the action", places("loose"))
    action("")
    assert places("loose") == [0.0, 1.5, 3.0], (command, "its own on the main timeline", places("loose"))

# Frame-by-frame layers grouped together, the same.
rig("a1")
layers.active = named("rig")
assert ops.layer.new_fbf_vector() == FIN
layers.active.name = "in"
if named("in").parent is None:
    layers.active = named("in")
    ops.layer.move_to_group(group=str(named("rig").id))
layers.active = named("rig")
assert ops.layer.new_fbf_vector() == FIN
layers.active.name = "out"
if named("out").parent:
    ops.layer.move_to_group(group="0")
doc.frame_current = 10
named("out").location_x = 3.0
doc.frame_current = 0
layers.active = named("rig")
assert ops.anim.action_new(name="wave") == FIN
doc.frame_current = 10
named("rig").bone_set("a1", angle=0.5)
pick("in", "out")
if ops.layer.group_as_fbf() == FIN:
    assert places("out") == [0.0, 0.0, 0.0], places("out")
    action("")
    assert places("out") == [0.0, 1.5, 3.0], places("out")
else:
    raise AssertionError("Group as Frame by Frame")

# --- Add to Switch from an action the switch isn't in ----------------------------------------------------------------
rig("a1")
ops.layer.new_switch()
layers.active.name = "mouth"
if named("mouth").parent:
    ops.layer.move_to_group(group="0")
mouth = str(named("mouth").id)
ops.layer.switch_add_child(layer=mouth)
ops.layer.switch_add_child(layer=mouth)
doc.frame_current = 10
ops.anim.keyframe_toggle(layer=mouth, paths="switch")
doc.frame_current = 0
layers.active = named("rig")
assert ops.anim.action_new(name="wave") == FIN
doc.frame_current = 5
named("rig").bone_set("a1", angle=0.5)
keys = [(k["frame"], k["value"]) for k in named("mouth").keyframes("switch")]
for more in ({"pick": "1"}, {}):
    assert ops.layer.switch_add_child(layer=mouth, **more) == NO, more
    assert len(named("mouth").children) == 2
    assert [(k["frame"], k["value"]) for k in named("mouth").keyframes("switch")] == keys, more
action("")
doc.frame_current = 5
assert ops.layer.switch_add_child(layer=mouth, pick="1") == FIN and len(named("mouth").children) == 3

# --- An action's Frame below 0 in the setup, under an action bone's -------------------------------------------------
group = rig("a1")
rig_id = str(group.id)
layers.active = group
assert ops.anim.action_new(name="wave") == FIN
doc.frame_current = 10
named("rig").bone_set("b1", angle=0.8)
doc.frame_current = 0
action("")
ops.armature.select_none()
named("rig").select_bone("a1")
assert ops.anim.action_new(name="a1", action_bone="1") == FIN
doc.frame_current = 10
named("rig").bone_set("a1", angle=1.0)
assert ops.anim.action_play_set(name="wave", layer=rig_id, frame="8") == FIN
doc.frame_current = 0
action("")
doc.frame_current = 20
named("rig").bone_set("a1", angle=0.5)
doc.auto_key = False
doc.frame_current = 20
assert ops.anim.action_play_set(name="wave", layer=rig_id, frame="1") == FIN


def frames():
    out = []
    for frame in (0, 5, 20, 25):
        doc.frame_current = frame
        out.append(round(next(a["frame"] for a in named("rig").actions if a["name"] == "wave"), 3))
    return out


before = frames()
assert min(before) < 0, before
ops.wm.save_copy(filepath=path)
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN
assert frames() == before, (frames(), before)
doc.auto_key = True


# --- Refused, nothing changed ----------------------------------------------------------------------------------------
def refused(what, call):
    was, steps = saved(), oanim.wm.undo_history()[1]
    assert call() == NO, what
    now = saved()
    for state in (was, now):
        state.pop("frame_current", None)
    assert now == was, (what, "left something changed")
    assert oanim.wm.undo_history()[1] == steps, what


rig("a1", "b1")
pick("d0", "d1")
for end in ("a2", "b2"):
    refused("a chain only one of the two has", lambda: ops.layer.parent_bone_set(chain_end=end))
refused("the same, Extend To", lambda: ops.layer.parent_bone_set(extend_to="a2"))
pick("d0")
refused("a new bone and another's chain", lambda: ops.layer.parent_bone_set(bone="b1", chain_end="a2"))
assert ops.layer.parent_bone_set(bone="b1", chain_end="b2") == FIN
layers.active = named("rig")
ops.armature.select_none()
refused("a collection for no bone",
        lambda: ops.armature.bone_collection_link(bone="nobody", collection="Made for nothing"))

print("test_edits_in_action: ok")
