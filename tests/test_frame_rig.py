"""The rig on frame-by-frame layers (anim/frame_by_frame.hh): bones and deforms bend every drawing alike, a stroke on a posed
frame lands where it was drawn, a deleted bone, a changed material and Symmetrize reach the drawings not shown too, and none
can be a deform's shape.

Run with:  OpenAnimate --background --python tests/test_frame_rig.py
"""

import json
import math
import os
import tempfile
import zipfile

import oanim

ops, wm = oanim.ops, oanim.wm
FIN, NO = {'FINISHED'}, {'CANCELLED'}


def fresh():
    global doc, layers
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc, layers = oanim.data.document, oanim.data.layers
    doc.auto_freeze_keys = False
    doc.auto_key = True
    doc.frame_current = 0
    ops.draw.preset_load(name="Ink")


def go(frame):
    doc.frame_current = frame


def named(name):
    return [l for l in layers.all() if l.name == name][0]


def path(u):
    return (-0.3 + 0.6 * u, 0.1 * math.sin(5 * u))


def stroke():
    rows = ["%f,%f,0.6,%f" % (*path(i / 59), i / 120) for i in range(60)]
    return ops.draw.stroke(samples=";".join(rows), pixel=2.0 / 1080)


def off(shown, wanted):
    return max(min(math.dist(a[:2], b[:2]) for b in shown) for a in wanted)


def edit():
    wm.set_edit_mode("EDIT_FRAME_0")


# What the stroke makes where nothing bends it.
fresh()
assert ops.layer.new_fbf_vector() == FIN
go(1)
assert stroke() == FIN
plain = [tuple(p) for p in layers.active.points]


def rigged(parent=None):
    """A frame-by-frame layer in a bone group whose bones turn on frame 5, with drawings on 1 and 5, both the same stroke
    where it was drawn."""
    global rig, art
    fresh()
    ops.layer.new_bone()
    rig = layers.active
    rig.name = "Rig"
    ops.armature.bone_add(name="arm", head_x="-0.5", head_y="0", tail_x="0", tail_y="0", parent="")
    ops.armature.bone_add(name="hand", head_x="0", head_y="0", tail_x="0.5", tail_y="0", parent="arm")
    ops.layer.new_fbf_vector()
    art = layers.active
    art.name = "Art"
    ops.layer.move_to_group(group=str(rig.id))
    art = named("Art")
    layers.active = art
    if parent:
        assert ops.layer.parent_bone_set(bone=parent) == FIN
    layers.active = named("Rig")
    for frame, turn in ((1, 0.0), (5, 0.6), (9, -0.4)):
        go(frame)
        named("Rig").bone_set("arm", angle=turn)
        named("Rig").bone_set("hand", angle=turn)
    ops.armature.select_none()
    layers.active = named("Art")


# --- A Parent Bone: each drawing where it was drawn, and carried from there ------------------------------------------------
rigged("hand")
for frame in (1, 5):
    go(frame)
    edit()
    assert (ops.fbf.drawing_new(here="1") if frame > 1 else FIN) == FIN
    assert stroke() == FIN
    assert off(named("Art").evaluated()[0], plain) < 1e-4, frame
assert [b["start"] for b in named("Art").exposures] == [1, 5]
go(5)
second_rest = [tuple(p) for p in named("Art").points]
assert off(second_rest, plain) > 0.05, "kept at rest"
go(9)
moved = named("Art").evaluated()[0]
assert off(moved, plain) > 0.05
# The first drawing shown there instead moves by the same bones.
assert ops.fbf.drawing_place(drawing="1", frame="9") == FIN
assert off(named("Art").evaluated()[0], moved) > 0.05
go(1)
assert off(named("Art").evaluated()[0], plain) < 1e-4, "the first is as it was"

# --- Weights: a deleted bone is let go of in every drawing -------------------------------------------------------------------
rigged()
for frame in (1, 5):
    go(frame)
    edit()
    assert (ops.fbf.drawing_new(here="1") if frame > 1 else FIN) == FIN
    assert stroke() == FIN
    ops.mesh.select_all()
    rig = named("Rig")
    hand = next(b for b in rig.bones if b["name"] == "hand")
    assert ops.weight.automatic() == FIN


def bones_used():
    return {name for weights in named("Art").weights for name, w in weights.items() if w > 0}


for frame in (1, 5):
    go(frame)
    assert bones_used() == {"arm", "hand"}, (frame, bones_used())
go(0)
layers.active = named("Rig")
named("Rig").select_bone("hand")
assert ops.armature.bone_delete() == FIN
layers.active = named("Art")
for frame in (1, 5):
    go(frame)
    assert bones_used() == {"arm"}, (frame, bones_used())


def weights_saved(name):
    """The bones' ids the layer's points name in the file, in every drawing."""
    path = os.path.join(tempfile.mkdtemp(), "weights.oanim")
    assert ops.wm.save_copy(filepath=path) == FIN
    with zipfile.ZipFile(path) as z:
        saved = json.loads(z.read("document.json"))["document"]["layers"]
    found, bones = set(), set()

    def walk(layer_list):
        for layer in layer_list:
            bones.update(b["id"] for b in layer.get("bones", []))
            if layer["name"] == name:
                for d in layer["frame_drawings"]:
                    for p in d["drawing"]["points"]:
                        found.update(w[0] for w in p.get("weights", []) if w[0])
            walk(layer.get("children", []))

    walk(saved)
    return found, bones


used, there = weights_saved("Art")
assert used and used <= there, ("weights left to a bone that is gone", used, there)

# --- A material changed reaches the drawings not shown; deleted, its shapes keep the look --------------------------------------
fresh()
assert ops.layer.new_fbf_vector() == FIN
layers.active.name = "Art"
for frame in (1, 5):
    go(frame)
    edit()
    assert (ops.fbf.drawing_new(here="1") if frame > 1 else FIN) == FIN
    assert stroke() == FIN
    ops.mesh.select_all()
    assert (ops.material.new(name="Skin") if frame == 1 else ops.material.assign(material="Skin")) == FIN
assert [m["users"] for m in oanim.data.materials] == [2], oanim.data.materials
width = named("Art").shape_style(0)["line_width"]
named("Art").set_shape_style(0, line_width=width * 3)
ops.mesh.select_none()
for frame in (1, 5):
    go(frame)
    assert abs(named("Art").shape_style(0)["line_width"] - width * 3) < 1e-6, frame
assert ops.material.remove(material="Skin") == FIN
assert ops.ed.undo() == FIN and [m["users"] for m in oanim.data.materials] == [2]
assert ops.ed.redo() == FIN
for frame in (1, 5):
    go(frame)
    assert abs(named("Art").shape_style(0)["line_width"] - width * 3) < 1e-6, frame

# --- Symmetrize turns every drawing over -------------------------------------------------------------------------------------
go(0)
named("Art").name = "Ear_L"
layers.active = named("Ear_L")
assert ops.layer.symmetrize() == FIN
for frame in (1, 5):
    go(frame)
    left, right = named("Ear_L").points, named("Ear_R").points
    assert left and len(left) == len(right), frame
    assert all(abs(a[0] + b[0]) < 1e-4 and abs(a[1] - b[1]) < 1e-4 for a, b in zip(left, right)), frame

# --- A cage bends every drawing, each resting on frame 0 -------------------------------------------------------------------------
fresh()
assert ops.layer.new_fbf_vector() == FIN
layers.active.name = "Art"
ops.layer.new()
cage = layers.active
cage.name = "Cage"
assert cage.add_primitive("BOX", [(-0.8, -0.6), (0.8, 0.6)])
layers.active = named("Art")
assert ops.object.modifier_add(type="CAGE_DEFORM") == FIN
named("Art").modifier_set(0, cage_method="MEAN_VALUE", layer="Cage", shape=cage.shapes[0][0])
layers.active = cage
for frame, tall in ((1, 1.0), (5, 1.5)):
    go(frame)
    for i, p in enumerate(cage.points):
        cage.set_point(i, (p[0], math.copysign(0.6 * tall, p[1])))
ops.mesh.select_none()
layers.active = named("Art")
for frame in (1, 5):
    go(frame)
    edit()
    assert (ops.fbf.drawing_new(here="1") if frame > 1 else FIN) == FIN
    assert stroke() == FIN
    assert off(named("Art").evaluated()[0], plain) < 1.0 / 1080, frame
go(5)
assert max(p[1] for p in named("Art").points) < max(p[1] for p in plain) * 0.8, "kept at rest"

# --- Not a deform's shape, however it is set -----------------------------------------------------------------------------------
named("Cage").modifiers  # (a plain layer)
assert ops.layer.convert_to_fbf(layer="Cage") == NO and not named("Cage").frame_by_frame
layers.active = cage
before = named("Cage").evaluated()[0]
assert ops.object.modifier_add(type="CAGE_DEFORM") == FIN
try:
    named("Cage").modifier_set(0, layer="Art")
except (ValueError, RuntimeError):
    pass
assert named("Cage").modifiers[0].get("layer") in (None, "", 0), named("Cage").modifiers[0]
print("frame rig: ok")
