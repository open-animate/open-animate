"""The Transform Layer tool on several layers at once, of any kind, in groups and on bones: its box is round all of them,
and its drags move, turn, scale and shear them as one thing, each layer's Location, Rotation, Scale and Shear set in its
own parent's space; one undo step, keyed as any edit. Locked layers stay, a layer inside a picked group goes with it, and
with one layer the box is as it was, in the layer's own space. A raster layer's box is round its paint.

Run with:  OpenAnimate --background --python tests/test_transform_layers.py
"""

import math
import os

import _oanim
import oanim

doc = oanim.data.document
layers = oanim.data.layers
ops = oanim.ops
wm = oanim.wm
MEDIA = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "media")
PROBES = [(0.0, 0.0), (0.3, 0.0), (0.0, 0.2)]
OK = {'FINISHED'}


class Push(oanim.types.Operator):
    """An undo step of the document as it is."""
    idname = "test.push"
    label = "Push"

    def execute(self, context):
        layers.active.name = layers.active.name
        return {"FINISHED"}


oanim.utils.register_class(Push)


def near(a, b, eps=2e-4):
    return all(abs(x - y) < eps for x, y in zip(a, b))


def named(name):
    return next(l for l in layers.all() if l.name == name)


def made(name, op, **args):
    if name != "Spare":
        layers.active = named("Spare")
    assert op(**args) == OK, name
    layers.active.name = name


def into(name, group):
    layers.active = named(name)
    assert ops.layer.move_to_group(group=str(named(group).id)) == OK


def place(name, x=0.0, y=0.0, turn=0.0, sx=1.0, sy=1.0, shear=0.0):
    l = named(name)
    l.location_x, l.location_y, l.rotation, l.scale_x, l.scale_y, l.shear_y = x, y, turn, sx, sy, shear


def box_drawing(name, half=0.1):
    made(name, ops.layer.new)
    layers.active.add_curve([(-half, -half), (half, -half), (half, half), (-half, half)], closed=True)


ALL = ["Vector", "Text", "Raster", "Media", "Rig", "Squashed Child", "On Bone", "Mirrored Child", "Group", "Switch"]


def scene():
    """A layer of each kind, all placed differently: two in a squashed and a mirrored group, one on a turned bone."""
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    for l in list(layers.all()):
        l.selected = False
    made("Spare", ops.layer.new)
    box_drawing("Vector")
    place("Vector", -0.6, 0.1, 30.0, 1.5, 0.8)
    made("Text", ops.layer.new_text, text="Hi", size="0.3", x="0.4", y="0.3")
    place("Text", 0.4, 0.3, 200.0)
    made("Raster", ops.layer.new_raster)
    _oanim.layer_raster_fill(named("Raster").id, -10, -20, 30, 40, 1.0, 0.0, 0.0, 1.0)
    place("Raster", 0.1, -0.4, -70.0, 1.2, 1.2, 20.0)
    made("Media", ops.media.add, filepath=os.path.join(MEDIA, "still.png"))
    place("Media", -0.2, 0.5, 15.0, 0.2, -0.3)
    made("Rig", ops.layer.new_bone)
    assert ops.armature.bone_add(name="B", head_x="0", head_y="0", tail_x="0", tail_y="0.4") == OK
    place("Rig", 0.5, -0.5, 10.0)
    # Two groups, not picked: what is in them is in a squashed space, or a mirrored one.
    made("Squashed", ops.layer.new_group)
    place("Squashed", 0.1, 0.0, 25.0, 2.0, 0.5)
    box_drawing("Squashed Child")
    into("Squashed Child", "Squashed")
    place("Squashed Child", 0.1, 0.1, 40.0)
    made("Mirrored", ops.layer.new_group)
    place("Mirrored", 0.0, 0.2, 50.0, -1.3, 1.3)
    box_drawing("Mirrored Child")
    into("Mirrored Child", "Mirrored")
    place("Mirrored Child", 0.2, 0.0, -35.0)
    # A bone group that isn't picked, a layer on its bone, the bone leaning.
    made("Arm", ops.layer.new_bone)
    assert ops.armature.bone_add(name="B", head_x="0.2", head_y="0", tail_x="0.5", tail_y="0.3") == OK
    ops.armature.select_none()
    box_drawing("On Bone")
    into("On Bone", "Arm")
    assert ops.layer.parent_bone_set(bone="B") == OK
    place("On Bone", 0.1, -0.1, 5.0)
    made("Group", ops.layer.new_group)
    place("Group", -0.4, -0.3, 100.0, 1.1, 1.1)
    box_drawing("In Group")
    into("In Group", "Group")
    made("Switch", ops.layer.new_switch)
    place("Switch", 0.3, 0.0, -10.0)
    pick(*ALL)
    assert ops.test.push() == OK


def pick(active, *others):
    for l in layers.all():
        l.selected = False
    layers.active = named(active)
    for name in others:
        named(name).selected = True


def probes(names):
    return {n: [named(n).to_document(p) for p in PROBES] for n in names}


def world_of(box, p):
    t = math.radians(box["turn"])
    return (math.cos(t) * p[0] - math.sin(t) * p[1], math.sin(t) * p[0] + math.cos(t) * p[1])


def check(before, change, what):
    for n, points in before.items():
        for p, was in zip(PROBES, points):
            got, want = named(n).to_document(p), change(was)
            assert near(got, want, 1e-3), (what, n, p, was, got, want)


# --- The box round them all ----------------------------------------------------------------------------------------
scene()
assert ops.wm.tool_transform_layer() == OK
box = wm.layer_box()
assert box["layers"][0] == named("Vector").id, "the active one first"
assert sorted(box["layers"]) == sorted(named(n).id for n in ALL), box["layers"]
assert box["turn"] == 0.0
lo, hi = box["lo"], box["hi"]
assert near(box["pivot"], ((lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2)), "the pivot is the middle of it"
for n in ("Vector", "Squashed Child", "On Bone", "In Group"):
    for p in named(n).points:
        q = named(n).to_document(p[:2])
        assert lo[0] - 1e-4 <= q[0] <= hi[0] + 1e-4 and lo[1] - 1e-4 <= q[1] <= hi[1] + 1e-4, (n, q, box)

# --- Moving, turning, scaling and shearing: each layer where the whole thing took it --------------------------------
before = probes(ALL)
spare = named("Spare").to_document((0.0, 0.0))
assert wm.layer_box_drag("G", (0.0, 0.0), (0.25, -0.15))
check(before, lambda p: (p[0] + 0.25, p[1] - 0.15), "move")
assert named("Spare").to_document((0.0, 0.0)) == spare, "not picked: left alone"
assert ops.ed.undo() == OK
check(before, lambda p: p, "one undo step puts every one back")
assert wm.layer_box()["layers"] == box["layers"], "still picked"


def about(pivot, f):
    return lambda p: tuple(a + b for a, b in zip(pivot, f((p[0] - pivot[0], p[1] - pivot[1]))))


def turned(degrees):
    c, s = math.cos(math.radians(degrees)), math.sin(math.radians(degrees))
    return lambda v: (c * v[0] - s * v[1], s * v[0] + c * v[1])


def dragged_turn(degrees):
    """A drag round the pivot by `degrees`."""
    b = wm.layer_box()
    pivot = world_of(b, b["pivot"])
    start = (1.0, 0.0)
    end = turned(degrees)(start)
    assert wm.layer_box_drag("R", (pivot[0] + start[0], pivot[1] + start[1]), (pivot[0] + end[0], pivot[1] + end[1]))
    return pivot


before = probes(ALL)
turns = {n: (named(n).rotation, named(n).scale_x, named(n).scale_y) for n in ALL}
pivot = dragged_turn(35.0)
check(before, about(pivot, turned(35.0)), "turn")
for n in ("Vector", "Text", "Raster", "Media", "Rig", "On Bone", "Group", "Switch"):
    r, sx, sy = turns[n]
    assert abs(named(n).rotation - (r + 35.0)) < 1e-3, (n, "only its Rotation", named(n).rotation, r)
    assert near((named(n).scale_x, named(n).scale_y), (sx, sy)), (n, "its scale as it was")
assert abs(named("Mirrored Child").rotation - (turns["Mirrored Child"][0] - 35.0)) < 1e-3, "the other way in a mirror"
# The box turns with them, and the middle stays its pivot.
assert abs(wm.layer_box()["turn"] - 35.0) < 1e-3, wm.layer_box()
wm.set_overlay("show", False)
wm.set_overlay("show", True)
assert abs(wm.layer_box()["turn"] - 35.0) < 1e-3, "kept with the overlays turned off and on"
assert ops.ed.undo() == OK
assert wm.layer_box()["turn"] == 0.0, "undone, the box is square again"

# A corner, the opposite one staying; Shift: both ways alike; the bottom edge slid.
for handle, shift, drag in ((2, False, (0.3, 0.12)), (2, True, (0.3, 0.12)), (5, False, (-0.2, 0.0)), (0, False, (4.0, 0.1))):
    scene()
    b = wm.layer_box()
    lo, hi = b["lo"], b["hi"]
    before = probes(ALL)
    ats = {0: lo, 2: hi, 5: (hi[0], (lo[1] + hi[1]) / 2)}
    anchor = {0: hi, 2: lo, 5: (lo[0], (lo[1] + hi[1]) / 2)}[handle]
    at = ats[handle]
    assert wm.layer_box_drag("S", at, (at[0] + drag[0], at[1] + drag[1]), handle=handle, shift=shift)
    fx = (at[0] + drag[0] - anchor[0]) / (at[0] - anchor[0])
    fy = (at[1] + drag[1] - anchor[1]) / (at[1] - anchor[1]) if handle != 5 else 1.0
    if shift:
        fx = fy = fx if abs(fx) > abs(fy) else fy
    check(before, about(anchor, lambda v: (fx * v[0], fy * v[1])), ("scale", handle, shift))
    if not shift:
        assert abs(named("Vector").rotation - 30.0) < 1e-3, "its Rotation stays, its Scale and Shear take the lean"
    if shift:
        assert abs(named("Vector").rotation - 30.0) < 1e-3 and abs(named("Vector").shear_y) < 1e-3, "no lean"
        assert near((named("Vector").scale_x, named("Vector").scale_y), (1.5 * fx, 0.8 * fx)), "a plain scale"
scene()
b = wm.layer_box()
lo, hi = b["lo"], b["hi"]
before = probes(ALL)
assert wm.layer_box_drag("K", (0.0, hi[1]), (0.3, hi[1]), handle=6)
k = 0.3 / (hi[1] - lo[1])
check(before, about(lo, lambda v: (v[0] + k * v[1], v[1])), "shear")

# The pivot: dragged, it stays with the layers, and is what they turn about.
scene()
b = wm.layer_box()
assert wm.layer_box_drag("P", world_of(b, b["pivot"]), (0.7, 0.6))
b = wm.layer_box()
assert near(b["pivot"], (0.7, 0.6)), b
before = probes(ALL)
assert near(dragged_turn(-50.0), (0.7, 0.6))
check(before, about((0.7, 0.6), turned(-50.0)), "about the pivot")
wm.layer_box_drag("G", (0.0, 0.0), (0.1, 0.2))
b = wm.layer_box()
assert near(world_of(b, b["pivot"]), (0.8, 0.8)), "moved along with them"
assert abs(b["turn"] + 50.0) < 1e-3, "a move keeps the box's turn"
pick("Vector", "Text")
b = wm.layer_box()
assert not near(world_of(b, b["pivot"]), (0.8, 0.8), 1e-2) and b["turn"] == 0.0, "other layers picked: their own middle"

# --- Locked layers stay, and one inside a picked group goes with it once ----------------------------------------------
scene()
named("Text").locked = True
pick("In Group", "Group", "Text", "Vector")
assert sorted(wm.layer_box()["layers"]) == sorted([named("Group").id, named("Vector").id]), wm.layer_box()
before = probes(["In Group", "Vector"])
text = probes(["Text"])
assert wm.layer_box_drag("G", (0.0, 0.0), (0.3, 0.0))
check(before, lambda p: (p[0] + 0.3, p[1]), "moved once")
check(text, lambda p: p, "locked")
# A locked active layer doesn't stop the others, and alone there is nothing to take.
pick("Text", "Vector")
assert wm.layer_box()["layers"] == [named("Vector").id]
pick("Text")
assert wm.layer_box()["layers"] == [] and not wm.layer_box_drag("G", (0.0, 0.0), (0.3, 0.0))

# --- Away from frame 0: every one keyed -------------------------------------------------------------------------------
scene()
doc.auto_key = True
pick("Vector", "Raster", "Group")
doc.frame_current = 10
dragged_turn(20.0)
for n in ("Vector", "Raster", "Group"):
    assert 10 in [k["frame"] for k in named(n).keyframes("rotation")], (n, named(n).keyframes("rotation"))
doc.frame_current = 0
assert abs(named("Vector").rotation - 30.0) < 1e-3, "the setup as it was"

# --- One layer: as it was, its box in its own space -------------------------------------------------------------------
scene()
pick("Raster")
PS = named("Raster").raster_info["pixel_size"]
b = wm.layer_box()
assert near(b["lo"], (-10 * PS, -20 * PS)) and near(b["hi"], (30 * PS, 40 * PS)), ("round its paint", b)
assert near(b["pivot"], (0.0, 0.0)), "its origin"
before = probes(["Raster"])
dragged_turn_start = named("Raster").rotation
origin = named("Raster").to_document((0.0, 0.0))
assert wm.layer_box_drag("R", (origin[0] + 1, origin[1]), (origin[0], origin[1] + 1))
assert abs(named("Raster").rotation - dragged_turn_start - 90.0) < 1e-3
check(before, about(origin, turned(90.0)), "one layer turned")
pick("Vector")
assert wm.layer_box_drag("S", (0.0, 0.0), (0.05, 0.0), handle=5)
assert near((named("Vector").rotation, named("Vector").shear_x, named("Vector").shear_y), (30.0, 0.0, 0.0)), "no lean"

# --- Snap: the layers themselves, by their middle or each to the cursor -------------------------------------------------
scene()
pick("Vector", "Text", "Squashed Child")
assert ops.wm.tool_transform_layer() == OK
wm.set_cursor((0.3, 0.2))
origins = {n: named(n).to_document((0.0, 0.0)) for n in ("Vector", "Text", "Squashed Child")}
middle = [sum(o[i] for o in origins.values()) / 3 for i in (0, 1)]
assert ops.view.snap_selected_to_cursor(use_offset="1") == OK
for n, o in origins.items():
    assert near(named(n).to_document((0.0, 0.0)), (o[0] + 0.3 - middle[0], o[1] + 0.2 - middle[1])), (n, o, middle, named(n).to_document((0.0, 0.0)), wm.layer_box())
assert ops.view.snap_selected_to_cursor(use_offset="0") == OK
for n in origins:
    assert near(named(n).to_document((0.0, 0.0)), (0.3, 0.2)), n
# --- Adding a layer of another kind to the picked ones keeps the tool; picking one alone brings its own back ------------
scene()
pick("Raster")
wm.tool_follow_layer()
assert ops.wm.tool_select() == OK
pick("Vector")
wm.tool_follow_layer()
assert ops.wm.tool_transform_layer() == OK
for picked in (("Text", "Vector"), ("Raster", "Text", "Vector"), ("Group", "Raster", "Text", "Vector")):
    pick(*picked)
    wm.tool_follow_layer()
    assert wm.tool() == "TRANSFORM_LAYER", (picked, wm.tool())
pick("Vector")
wm.tool_follow_layer()
ops.wm.tool_select()
pick("Raster")
wm.tool_follow_layer()
pick("Vector")
wm.tool_follow_layer()
assert wm.tool() == "SELECT", ("alone, a kind's own tool", wm.tool())
print("transform layers: ok")
