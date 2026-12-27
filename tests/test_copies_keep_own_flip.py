"""A bone flipped along its own length (its scale along under 0) runs against its angle. Its mirrored copy, by
Symmetrize on the bones or on their bone layer, is its mirror image, at rest and as keyed; pasted into another bone
layer it runs as it did, as a root or on the bone its parent is named after. The bone on it goes with it.

Run with:  OpenAnimate --background --python tests/test_copies_keep_own_flip.py
"""

import math

import oanim

ops, doc, layers, wm = oanim.ops, oanim.data.document, oanim.data.layers, oanim.wm
FIN = {'FINISHED'}


def named(name):
    return next(l for l in layers.all() if l.name == name)


def bone(name, layer="Rig"):
    return next(b for b in named(layer).bones if b["name"] == name)


def look(frame):
    """Go to `frame`, everything there worked out again."""
    doc.frame_current = frame + 1
    doc.frame_current = frame


def add(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]),
                                 tail_y=repr(tail[1]), parent=parent) == FIN
    ops.armature.select_none()


def pick(*names, layer="Rig"):
    layers.active = named(layer)
    ops.armature.select_none()
    for name in names:
        named(layer).select_bone(name, extend=True)


def new_rig(name="Rig"):
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = name


def rig():
    """A body, an arm on it and a hand connected to the arm."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0
    new_rig()
    add("Body", (0, -1), (0, -0.5))
    add("Arm", (0, 0), (0.8, 0.2), "Body")
    add("Hand", (0.8, 0.2), (1.2, 0.6), "Arm")
    assert ops.armature.bone_relations_set(bone="Hand", connected="1") == FIN


def mirrored(p):
    return -p[0], p[1]


def ends(name, layer="Rig"):
    b = bone(name, layer)
    return [named(layer).to_document(b[end]) for end in ("head", "tail")]


def near(got, want, what):
    for p, q in zip(got, want):
        assert math.dist(p, q) < 1e-3, (what, got, want)


def fins(scale, tip):
    """A fin on the body and a tip on the fin, keyed on frame 12; `scale` and `tip` their scales."""
    rig()
    add("Fin_L", (0.3, 0), (0.7, 0.3), "Body")
    add("Tip_L", (0.7, 0.3), (0.9, 0.7), "Fin_L")
    named("Rig").bone_set("Fin_L", scale=scale)
    named("Rig").bone_set("Tip_L", scale=tip)
    look(12)
    for name, by in (("Fin_L", 0.5), ("Tip_L", 0.3)):
        named("Rig").bone_set(name, angle=bone(name)["angle"] + by)
    look(0)


NAMES = ("Fin_L", "Tip_L")
for scale, tip in (((1, 1), (1, 1)), ((1, -1), (1, 1)), ((1, 1), (1, -1)), ((-1, -1), (1, -1))):
    what = ("fin", scale, "tip", tip)

    fins(scale, tip)
    pick(*NAMES)
    assert ops.armature.symmetrize() == FIN
    for name in NAMES:
        near(ends(name.replace("_L", "_R")), [mirrored(p) for p in ends(name)], (what, "Symmetrize, bones", name))
    assert bone("Fin_R")["scale"] == bone("Fin_L")["scale"]

    fins(scale, tip)
    named("Rig").name = "Rig_L"
    layers.active = named("Rig_L")
    assert ops.layer.symmetrize() == FIN
    there = {b["name"] for b in named("Rig_R").bones}
    for at in (0, 12):
        look(at)
        for name in NAMES:
            other = name.replace("_L", "_R")
            near(ends(other if other in there else name, "Rig_R"), [mirrored(p) for p in ends(name, "Rig_L")],
                 (what, "Symmetrize, the layer, on frame", at, name))

    for on_body in (False, True):
        fins(scale, tip)
        was = {}
        for at in (0, 12):
            look(at)
            was[at] = [ends(name) for name in NAMES]
        look(0)
        pick(*NAMES)
        assert ops.armature.copy() == FIN
        new_rig("Other")
        if on_body:
            add("Body", (0, -1), (0, -0.5))
        layers.active = named("Other")
        assert ops.armature.paste(keyframes="1") == FIN
        assert bool(bone("Fin_L", "Other")["parent"]) == on_body
        for at in (0, 12):
            look(at)
            for name, before in zip(NAMES, was[at]):
                near(ends(name, "Other"), before,
                     (what, "pasted on the body" if on_body else "pasted as a root", "on frame", at, name))

print("OK: copies of a bone flipped along its length run as it does")
