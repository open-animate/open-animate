"""What hangs from a bone moved, turned or sized without its children (posed) keeps its size, its width too, and so do the
drawing and the bone on it; and it stays under a parent whose constraints take a part of the edit.

Run with:  OpenAnimate --background --python tests/test_children_put_back.py
"""

import math

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
OK = {'FINISHED'}


def layer(name):
    return next(l for l in layers.all() if l.name == name)


def rig(bones):
    """A new document with these bones: (name, head, tail, parent)."""
    assert ops.wm.read_homefile(confirmed="1") == OK
    doc.frame_current = 0
    doc.auto_key = True
    assert ops.layer.new_bone() == OK
    layers.active.name = "Rig"
    for name, a, b, parent in bones:
        ops.armature.bone_add(name=name, head_x=str(a[0]), head_y=str(a[1]), tail_x=str(b[0]), tail_y=str(b[1]),
                              parent=parent)
        ops.armature.select_none()


def pick(*names):
    layers.active = layer("Rig")
    ops.armature.select_none()
    for n in names:
        layer("Rig").select_bone(n, extend=True)


def shown():
    return {b["name"]: [tuple(b["head"][:2]), tuple(b["tail"][:2])] for b in layer("Rig").bones}


def apart(a, b):
    return max(math.dist(p, q) for p, q in zip(a, b))


LEG = [("Thigh", (.3, 1), (.8, .2), ""), ("Shin", (.8, .2), (.7, -.8), "Thigh"), ("Foot", (.7, -.8), (1.1, -.9), "Shin")]

# --- Resized without its children: they keep their width, and so do a drawing and a bone on them ---------------------------
for edit, options in (("resize", dict(scale="1.5")), ("resize", dict(scale="1.5", axis="1")), ("transform", dict(scale_x="1.6")),
                      ("rotate", dict(angle="30"))):
    rig(LEG)
    assert ops.layer.new() == OK
    layers.active.name = "Leg"
    layers.active.add_curve([(.6, .2), (1, .2), (.9, -.8), (.5, -.8)], closed=True, fill=True)
    if layer("Leg").parent is None:
        assert ops.layer.move_to_group(group=str(layer("Rig").id)) == OK
        layers.active = layer("Leg")
    assert ops.layer.parent_bone_set(bone="Shin", deform="LAYER") == OK
    doc.frame_current = 10
    pick("Thigh")
    look = lambda: dict(shown(), Leg=[tuple(p[:2]) for p in layer("Leg").shown()[0]])
    was = look()
    assert getattr(ops.armature, edit)(**options, **({} if edit == "transform" else {"without_children": "1"})) == OK
    now = look()
    assert now["Thigh"] != was["Thigh"] or options.get("axis") == "1"
    for n in ("Shin", "Foot", "Leg"):
        assert apart(was[n], now[n]) < 2e-3, (edit, options, n, was[n], now[n])

# --- And under a parent whose constraint takes a part of its turn ----------------------------------------------------------
rig(LEG + [("Src", (-1, 1), (-.6, 1.4), "")])
pick("Thigh")
assert ops.armature.constraint_add(type="COPY_ROTATION", bone="Thigh") == OK
layer("Rig").bone_constraint_set("Thigh", 0, target="Src", influence=.6)
doc.frame_current = 10
layer("Rig").bone_set("Src", angle=1.9)
doc.frame_current = 0
doc.frame_current = 10
pick("Thigh")
was = shown()
assert ops.armature.rotate(angle="40", without_children="1") == OK
now = shown()
assert apart(was["Thigh"], now["Thigh"]) > .05
for n in ("Shin", "Foot"):
    assert apart(was[n], now[n]) < 2e-3, ("a constrained parent", n, was[n], now[n])

print("children put back: ok")
