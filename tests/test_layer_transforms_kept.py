"""A render works each layer's transform out once (LayerTransformScope in data/document_layers.cc).

Its signatures, masks and drawings ask for the same layers' transforms many times over, each time down every group from
the top with the bones that carry them: a third of the time of a big rig's pan. Kept for the render, they must be the
same to the bit as worked out alone: through groups, bone layers inside bone layers, a layer and a group following a
bone (whole, by an end, bent with it), on the setup frame and off it.

Run with:  OpenAnimate --background --python tests/test_layer_transforms_kept.py
"""

import oanim
from oanim import _oanim

ops = oanim.ops
layers = oanim.data.layers
doc = oanim.data.document
ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document
doc.frame_current = 0


def bones(name, *made):
    ops.layer.new_bone()
    rig = layers.active
    rig.name = name
    for bone, head, tail, parent in made:
        assert ops.armature.bone_add(name=bone, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]),
                                     tail_y=repr(tail[1]), parent=parent) == {'FINISHED'}
        ops.armature.select_none()
    return rig


def drawing(name, group):
    ops.layer.new()
    layers.active.name = name
    layers.active.add_curve([(1.2, 0.0), (1.0, 0.2), (0.8, 0.0), (1.0, -0.2)], closed=True, fill=True)
    ops.layer.move_to_group(group=str(group.id))
    return next(l for l in layers.all() if l.name == name)


def follow(layer, bone, **how):
    layers.active = layer
    assert ops.layer.parent_bone_set(bone=bone, **how) == {'FINISHED'}


outer = bones("outer", ("Upper", (0, 0), (1, 0), ""), ("Fore", (1, 0), (2, 0), "Upper"))
whole = drawing("whole", outer)
follow(whole, "Upper", deform="LAYER")
end = drawing("end", outer)
follow(end, "Fore", deform="LAYER", attached_to="TAIL", turn="HALF")
bent = drawing("bent", outer)
follow(bent, "Fore")
ops.layer.new_group()
group = layers.active
group.name = "group"
ops.layer.move_to_group(group=str(next(l for l in layers.all() if l.name == "outer").id))
group = next(l for l in layers.all() if l.name == "group")
follow(group, "Upper", deform="LAYER")
inside = drawing("inside", group)
# (One with a Parent Bone of its own in the group: the group's wins over it.)
both = drawing("both", outer)
follow(both, "Fore", deform="LAYER")
layers.active = next(l for l in layers.all() if l.name == "both")
ops.layer.move_to_group(group=str(group.id))
inner = bones("inner", ("Tip", (0, 1), (0, 2), ""))
layers.active = inner
ops.layer.move_to_group(group=str(group.id))
inner = next(l for l in layers.all() if l.name == "inner")
deep = drawing("deep", inner)
follow(deep, "Tip", deform="LAYER")
for i, name in enumerate(("outer", "group", "inside", "inner", "deep", "end")):
    layer = next(l for l in layers.all() if l.name == name)
    layer.location_x, layer.location_y = 0.3 * i - 0.5, 0.2 - 0.1 * i
    layer.rotation = 0.17 * (i + 1)

doc.auto_key = True
doc.frame_current = 10
by = {l.name: l for l in layers.all()}
by["outer"].bone_set("Upper", angle=0.7, scale=(1.0, 1.4))
by["outer"].bone_set("Fore", angle=-0.4)
by["inner"].bone_set("Tip", angle=1.1)
for frame in (0, 5, 10):
    doc.frame_current = frame
    most, count = _oanim.layer_transforms_kept_check()
    assert count >= 8 and most == 0.0, (frame, "the most apart, layers", most, count)
print("layer transforms kept: ok")
