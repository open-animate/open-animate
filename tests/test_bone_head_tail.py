"""Deform: Curve's Head and Tail: how much of a bone by each end keeps the drawing's size as the bone stretches.

A drawing follows its Parent Bone by its points (Deform: Curve, once Points and Curve apart): with Head and Tail 0 a
straight bone moves all of it as one, what reaches past its ends too, and a bendy one bends it. Head or Tail above 0
keeps the drawing's length and width along that much of the bone, the body between taking all of the stretch, so the
drawing still reaches the tip. All of one end stretches nothing (once Attached To with Curve). Between two ends a tenth
of the bone at least is body.

Run with:  OpenAnimate --background --python tests/test_bone_head_tail.py
"""

import json
import math
import os
import pathlib
import tempfile
import zipfile

import _oanim
import oanim

ops = oanim.ops
XS = [k / 20 for k in range(-4, 25)]
Y = 0.1


def dist(a, b):
    return math.hypot(a[0] - b[0], a[1] - b[1])


def near(a, b, what, tol=1e-4):
    assert dist(a, b) < tol, (what, a, b)


def find(name):
    return next(l for l in oanim.data.layers.all() if l.name == name)


def here():
    global doc, layers, rig
    doc, layers = oanim.data.document, oanim.data.layers
    rig = next((l for l in layers.all() if l.bones), None)


def drawing(name, xs, y=Y):
    ops.layer.new()
    layers.active.name = name
    layers.active.add_curve([(x, y) for x in xs])
    ops.layer.move_to_group(group=str(rig.id))
    layers.active = find(name)


def scene(xs=XS):
    """Upper, 1 long, with Fore connected on for 1 more, neither bendy; Strip, a line beside them."""
    global rig
    ops.wm.read_homefile(confirmed="1")
    here()
    doc.auto_freeze_keys = False
    doc.frame_current = 0
    ops.layer.new_bone()
    rig = layers.active
    for name, a, b, parent in (("Upper", 0, 1, ""), ("Fore", 1, 2, "Upper")):
        assert ops.armature.bone_add(name=name, head_x=repr(a), head_y="0", tail_x=repr(b), tail_y="0",
                                     parent=parent) == {'FINISHED'}
        ops.armature.select_none()
    assert ops.armature.bone_relations_set(bone="Fore", connected="1", keep_end_distance="0") == {'FINISHED'}
    drawing("Strip", xs)
    doc.auto_key = True


def bind(name="Strip", **args):
    doc.frame_current = 0
    layers.active = find(name)
    return ops.layer.parent_bone_set(**args)


def pose(name="Upper", length=1.0, width=1.0, **more):
    doc.frame_current = 10
    rig.bone_set(name, scale=(width, length), **more)
    doc.frame_current = 10


def shown(name="Strip"):
    l = find(name)
    return [l.to_document(q) for q in l.evaluated()[0]]


def at(x, name="Strip"):
    return shown(name)[XS.index(x)]


def ends(name="Strip"):
    l = find(name)
    return round(l.parent_bone_head, 4), round(l.parent_bone_tail, 4)


# --- 0 and 0 on a straight bone: all of it moves with the bone, past its ends too, wider with it -------------------------
scene()
assert bind(bone="Upper") == {'FINISHED'}
strip = find("Strip")
assert strip.parent_bone_deform == "CURVE" and ends() == (0, 0)
for length, width in ((2.0, 1.0), (0.5, 1.0), (1.0, 2.0), (1.6, 0.5)):
    pose(length=length, width=width)
    for x, p in zip(XS, shown()):
        near(p, (x * length, Y * width), ("all of it with the bone", length, width))

# A bendy bone lying straight says the same, so turning Bendy Bones on moves nothing.
doc.frame_current = 0
layers.active = find("Strip")
assert ops.armature.bendy_set(bones="Upper", bendy="1") == {'FINISHED'}
for length, width in ((2.0, 1.0), (0.5, 1.0), (1.0, 2.0), (1.6, 0.5)):
    pose(length=length, width=width)
    for x, p in zip(XS, shown()):
        near(p, (x * length, Y * width), ("bendy and straight", length, width), 2e-4)

# --- Curve bends only along a bendy bone, and doesn't make one ----------------------------------------------------------
scene()
assert bind(bone="Upper", deform="CURVE") == {'FINISHED'}
assert not any(b["bendy"] for b in rig.bones), "Curve leaves the bone straight"
assert ops.armature.bendy_set(bones="Upper|Fore") == {'FINISHED'}
assert all(b["bendy"] for b in rig.bones), "several bones by name"
pose("Fore", angle=math.pi / 2)
assert abs(dist(at(0.0), (0, 0)) - Y) < 1e-4, ("bent: turned about the head", at(0.0))
assert abs(at(0.5)[1] - Y) > 0.02, ("bent along the curve", at(0.5))

# --- Head 25%: the part by the head keeps its size at any length, the tip still reached ---------------------------------
for turn in (0.0, 2.0):
    scene()
    assert bind(bone="Upper", head="0.25") == {'FINISHED'}
    assert ends() == (0.25, 0)
    doc.frame_current = 0
    for x, p in zip(XS, shown()):
        near(p, (x, Y), "Setup: where it was drawn")
    for length in (0.6, 1.5, 2.0, 4.0):
        pose(length=length, width=1.7, angle=turn)
        co, si = math.cos(turn), math.sin(turn)
        got = [(p[0] * co + p[1] * si, p[1] * co - p[0] * si) for p in shown()]
        for x, p in zip(XS, got):
            if x <= 0.25:
                near(p, (x, Y), ("by the head: its own size", length, x), 2e-3)
        near(got[XS.index(1.0)], (length, Y * 1.7), ("the tip is reached", length), 1e-3)
        assert all(b[0] > a[0] for a, b in zip(got, got[1:])), ("in order", length, got)
        assert abs(got[XS.index(0.7)][1] - Y * 1.7) < 1e-3, "the body is as wide as the bone"

# --- Tail 25%: the same from the tip; both ends: only what is between ----------------------------------------------------
scene()
assert bind(bone="Upper", tail="0.25") == {'FINISHED'}
for length in (0.6, 2.0, 4.0):
    pose(length=length)
    for x, p in zip(XS, shown()):
        if x >= 0.75:
            near(p, (length - 1 + x, Y), ("by the tail: its own size", length, x), 2e-3)
    near(at(0.0), (0, Y), "from the head", 1e-3)
assert bind(head="0.3", tail="0.3") == {'FINISHED'}
pose(length=2.0)
for x, p in zip(XS, shown()):
    if x <= 0.3:
        near(p, (x, Y), ("both: by the head", x), 2e-3)
    elif x >= 0.7:
        near(p, (1 + x, Y), ("both: by the tail", x), 2e-3)

# Shorter than the ends leave room for: they shrink too, nothing folds over, the tip still met.
pose(length=0.3)
got = shown()
assert all(b[0] > a[0] for a, b in zip(got, got[1:])), ("in order on a short bone", got)
near(at(0.0), (0, Y), "short: the head", 1e-3)
near(at(1.0), (0.3, Y), "short: the tip", 1e-3)
# What reaches past the joints has room: its own size however short the bone, as a round end on an elbow.
for chain in (False, True):
    scene()
    assert bind(bone="Upper", head="0.35", tail="0.35", **({"chain_end": "Fore"} if chain else {})) == {'FINISHED'}
    end = 2.0 if chain else 1.0
    for length in (2.0, 0.8, 0.6, 0.43, 0.2):
        pose(length=length)
        now = length + end - 1
        if chain:
            pose("Fore", length=length)
            now = 2 * length
        for x, p in zip(XS, shown()):
            if x <= 0:
                near(p, (x, Y), ("past the head", chain, length, x), 1e-3)
            elif x >= end:
                near(p, (now + x - end, Y), ("past the tip", chain, length, x), 1e-3)

# --- All of an end: nothing stretches, the drawing at that end -----------------------------------------------------------
for args, off in (({"head": "1"}, 0.0), ({"tail": "1"}, 1.0)):
    scene()
    assert bind(bone="Upper", **args) == {'FINISHED'}
    for length in (0.5, 2.0):
        pose(length=length, width=1.5)
        for x, p in zip(XS, shown()):
            near(p, (x + off * (length - 1), Y), ("one end's all", args, length))

# The next percent never moves it much more than the last did, up to and at both ends of the slider.
scene()
assert bind(bone="Upper") == {'FINISHED'}
last = None
for k in range(0, 101):
    bind(head=repr(k / 100))
    pose(length=2.0, width=1.5)
    now = shown()
    if last:
        most = max(dist(a, b) for a, b in zip(last, now))
        assert most < 0.18, ("no jump on the way", k, most)
    last = now
    doc.frame_current = 0

# --- One end pushes the other back; a tenth of the bone at least is body between them -------------------------------------
scene()
assert bind(bone="Upper", head="0.5", tail="0.3") == {'FINISHED'}
assert ends() == (0.5, 0.3)
assert bind(tail="0.7") == {'FINISHED'} and ends() == (0.2, 0.7)
assert bind(head="1") == {'FINISHED'} and ends() == (1, 0)
assert bind(head="1") == {'CANCELLED'}, "pressed twice changes nothing"
assert bind(head="7") == {'CANCELLED'}, "held to 1"
ops.ed.undo()
assert ends() == (0.2, 0.7), "one undo step"
doc.frame_current = 10
layers.active = find("Strip")
assert ops.layer.parent_bone_set(head="0.5") == {'FINISHED'} and doc.frame_current == 10, "set on any frame"
doc.frame_current = 0
assert find("Strip").parent_bone_head == 0.5, "the same on every frame"
doc.frame_current = 10
assert bind(deform="LAYER", head="0.5") == {'CANCELLED'} and find("Strip").parent_bone_deform == "CURVE"

# --- A pin has no ends; the amounts are let go of with the bone that had them ---------------------------------------------
layers.active = rig
doc.frame_current = 0
assert ops.armature.pin_add(name="Pin", x=0.5, y=1) == {'FINISHED'}
assert bind(bone="Pin") == {'FINISHED'} and ends() == (0, 0)
assert bind(head="0.5") == {'CANCELLED'} and ends() == (0, 0)
assert bind(attached_to="TAIL") == {'CANCELLED'} and find("Strip").parent_bone_deform == "CURVE"

# --- Layer and Curve say an end the same way: attached to it, or all of it that end's --------------------------------------
scene()
assert bind(bone="Upper", tail="1") == {'FINISHED'}
assert bind(deform="LAYER") == {'FINISHED'}
strip = find("Strip")
assert (strip.parent_bone_deform, strip.parent_bone_attached_to, ends()) == ("LAYER", "TAIL", (0, 0))
pose(length=2.0)
near(at(0.5), (1.5, Y), "Layer: whole at the tail")
assert bind(deform="CURVE") == {'FINISHED'}
assert (strip.parent_bone_deform, strip.parent_bone_attached_to, ends()) == ("CURVE", "BODY", (0, 1))
# Names from before: Points is Curve, Rigid is Layer.
assert bind(deform="POINTS") == {'CANCELLED'}
assert bind(deform="RIGID") == {'FINISHED'} and strip.parent_bone_deform == "LAYER"

# --- A chain: Head of its whole length; the joint stays on the drawing's while the body has room by it ----------------------
LONG = [k / 10 for k in range(0, 21)]
scene(xs=LONG)
assert bind(bone="Upper", chain_end="Fore") == {'FINISHED'}
assert all(b["bendy"] for b in rig.bones), "a chain is for bending along"
pose(length=1.8)
for x, p in zip(LONG, shown()):
    near(p, (1.8 * x if x <= 1 else 0.8 + x, Y), ("each bone stretches what is along it", x), 0.04 if 0.9 < x < 1.1 else 2e-3)
assert bind(head="0.2") == {'FINISHED'}
pose(length=1.8)
got = shown()
for x, p in zip(LONG, got):
    if x <= 0.4:
        near(p, (x, Y), ("the chain's first fifth", x), 2e-3)
near(got[10], (1.8, Y), "the joint", 0.01)
near(got[20], (2.8, Y), "the tip", 1e-3)
# All of the first bone kept: what it stretches goes on to the body after it, the tip still met.
assert bind(head="0.6") == {'FINISHED'}
pose(length=1.8)
got = shown()
near(got[10], (1.0, Y), "a joint in the head's part keeps its place in the drawing", 2e-3)
near(got[20], (2.8, Y), "the tip", 1e-3)

# --- A flipped bone: the drawing across it, the head's part its own size ---------------------------------------------------
scene()
assert bind(bone="Upper", head="0.25") == {'FINISHED'}
pose(length=2.0, width=-1.0)
near(at(0.2), (0.2, -Y), "flipped", 2e-3)
near(at(1.0), (2.0, -Y), "flipped: the tip", 1e-3)

# --- A group's amounts, for each drawing inside ------------------------------------------------------------------------------
scene()
drawing("Twin", XS)
ops.layer.new_group()
layers.active.name = "Arm"
ops.layer.move_to_group(group=str(rig.id))
layers.active = find("Twin")
ops.layer.move_to_group(group=str(find("Arm").id))
assert bind("Strip", bone="Upper", head="0.4") == {'FINISHED'}
assert bind("Arm", bone="Upper", head="0.4") == {'FINISHED'}
assert find("Arm").parent_bone_deform == "CURVE" and ends("Arm") == (0.4, 0)
pose(length=2.0)
for a, b in zip(shown("Strip"), shown("Twin")):
    near(a, b, "as a drawing of its own")

# --- Saved and opened, copied; files from before ------------------------------------------------------------------------------
layers.active = find("Strip")
assert ops.layer.duplicate() == {'FINISHED'}
assert (round(layers.active.parent_bone_head, 4), round(layers.active.parent_bone_tail, 4)) == (0.4, 0), "a copy keeps them"
ops.ed.undo()
pose(length=2.0)
before = shown("Strip")
with tempfile.TemporaryDirectory() as tmp:
    path = pathlib.Path(tmp) / "ends.oanim"
    assert ops.wm.save_as_mainfile(filepath=str(path)) == {'FINISHED'}

    def opened(change=None):
        """The file opened again, each layer's JSON by name through `change` first."""
        to = pathlib.Path(tmp) / "changed.oanim"
        with zipfile.ZipFile(path) as z, zipfile.ZipFile(to, "w") as out:
            for item in z.infolist():
                data = z.read(item.filename)
                if item.filename == "document.json" and change:
                    root = json.loads(data)

                    def walk(node):
                        for v in node.values() if isinstance(node, dict) else node:
                            if isinstance(v, dict) and "parent_bone_deform" in v:
                                change(v)
                            if isinstance(v, (dict, list)):
                                walk(v)
                    walk(root)
                    data = json.dumps(root).encode()
                out.writestr(item, data)
        assert ops.wm.open_mainfile(filepath=str(to), confirmed="1") == {'FINISHED'}
        here()
        doc.frame_current = 10

    opened()
    assert ends("Strip") == (0.4, 0) and ends("Arm") == (0.4, 0)
    for a, b in zip(before, shown("Strip")):
        near(a, b, "shows the same after opening")

    def old(**values):
        def change(j):
            if j["name"] == "Strip":
                for key in ("parent_bone_head", "parent_bone_tail", "parent_bone_attach", "parent_bone_chain_end"):
                    j.pop(key, None)
                j.update(values)
        return change

    opened(old(parent_bone_deform="POINTS"))
    assert find("Strip").parent_bone_deform == "CURVE" and ends("Strip") == (0, 0)
    near(at(0.5), (1.0, Y), "Points: with the bone, as it was")
    near(at(1.2), (2.4, Y), "Points: past the bone too")
    opened(old(parent_bone_deform="POINTS", parent_bone_chain_end=2))
    assert not _oanim.layer_parent_bone_chain(find("Strip").id), "a chain Points had set aside isn't taken up"
    opened(old(parent_bone_deform="CURVE", parent_bone_attach="TAIL"))
    strip = find("Strip")
    assert (strip.parent_bone_deform, strip.parent_bone_attached_to, ends("Strip")) == ("CURVE", "BODY", (0, 1))
    near(at(0.5), (1.5, Y), "Curve from the tail, as it was")
    opened(old(parent_bone_deform="POINTS", parent_bone_attach="TAIL"))
    strip = find("Strip")
    assert (strip.parent_bone_deform, strip.parent_bone_attached_to) == ("LAYER", "TAIL")
    near(at(0.5), (1.5, Y), "whole at the tail, as it was")
    # Numbers no file should have.
    for head, tail, want in ((5, 0.5, (1, 0)), (-3, 0.5, (0, 0.5)), ("x", None, (0, 0)), (0.7, 0.7, (0.7, 0.2))):
        opened(old(parent_bone_deform="CURVE", parent_bone_head=head, parent_bone_tail=tail))
        assert ends("Strip") == want, (head, tail, ends("Strip"))

# --- What has no points to bend, in such a group, rides whole at the end that keeps its size -------------------------------
def corners(name):
    return [find(name).to_document(p) for p in ((0.0, 0.0), (1.0, 0.0), (0.0, 1.0))]


for amounts, off in (({"head": "1"}, 0.0), ({"tail": "1"}, 1.0), ({"head": "0", "tail": "0"}, None)):
    scene()
    ops.layer.new_group()
    layers.active.name = "Sign"
    ops.layer.move_to_group(group=str(rig.id))
    ops.layer.new_text(text="Hi")
    layers.active.name = "Words"
    ops.layer.move_to_group(group=str(find("Sign").id))
    was = corners("Words")
    assert bind("Sign", bone="Upper", deform="CURVE", **amounts) == {'FINISHED'}
    pose(length=2.0)
    now = corners("Words")
    if off is None:
        near(now[1], (2 * was[1][0], was[1][1]), "with no end kept, stretched with the bone", 1e-3)
        continue
    for a, b in zip(was, now):
        near((a[0] + off, a[1]), b, ("not stretched, at the end kept", amounts), 1e-3)

# --- Points far beside a widened bone go where they are put ----------------------------------------------------------------
FAR = [(-0.2 + 0.2 * k, (1.9 if k % 2 else -1.9) * (0.6 + 0.05 * k)) for k in range(8)]
for length in (0.8, 1.6):
    for edit in ("G", "ONLY_BONES"):
        scene()
        ops.layer.new()
        layers.active.name = "Wide"
        layers.active.add_curve(FAR)
        ops.layer.move_to_group(group=str(rig.id))
        assert bind("Wide", bone="Upper", head="0.3", tail="0.3") == {'FINISHED'}
        doc.auto_key = True
        doc.frame_current = 10
        rig.bone_set("Upper", scale=(1.5, length))
        doc.frame_current = 11
        doc.frame_current = 10
        was = shown("Wide")
        if edit == "G":
            layers.active = find("Wide")
            find("Wide").select_points(range(8))
            assert ops.mesh.translate(move_x="0.2", move_y="0.1") == {'FINISHED'}
            was = [(x + 0.2, y + 0.1) for x, y in was]
        else:
            layers.active = rig
            ops.armature.select_none()
            rig.select_bone("Upper")
            assert ops.armature.rotate(angle="-12", posing="1", only_bones="1") == {'FINISHED'}
        for a, b in zip(was, shown("Wide")):
            near(a, b, ("put beside a widened bone", edit, length), 2e-3)

print("bone head and tail: ok")
