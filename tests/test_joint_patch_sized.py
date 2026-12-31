"""A When Bent Joint Patch's crease is the same share of the figure whatever size that is: keyed bigger or smaller by its bone
layer or its hips, turned over, or sized one way only. At its own size it is as long as it ever was.

Run with:  OpenAnimate --background --python tests/test_joint_patch_sized.py
"""

import math

import oanim

mask, layer, armature = oanim.ops.mask, oanim.ops.layer, oanim.ops.armature
layers, doc = oanim.data.layers, oanim.data.document
DONE = {'FINISHED'}


def fresh():
    global layers, doc
    assert oanim.ops.wm.read_homefile(confirmed="1") == DONE
    layers, doc = oanim.data.layers, oanim.data.document
    doc.frame_current = 0


def find(name):
    return next(l for l in layers.all() if l.name == name)


def into(name, group):
    layers.active = find(name)
    if find(name).parent is None or find(name).parent.name != group:
        assert layer.move_to_group(group=str(find(group).id)) == DONE


def rig(name):
    assert layer.new_bone() == DONE
    layers.active.name = name


def bone(rig_name, name, head, tail, parent=""):
    layers.active = find(rig_name)
    armature.select_none()
    assert armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                             parent=parent) == DONE


def bar(name, x0, x1, group, on, y=0.0):
    """A limb from x0 to x1 with round ends, on a bone."""
    layer.new()
    l = layers.active
    l.name = name
    ring = [math.pi * (k / 6 - 0.5) for k in range(7)]
    lo, hi = min(x0, x1), max(x0, x1)
    l.add_curve([(hi + 0.15 * math.cos(a), y + 0.15 * math.sin(a)) for a in ring] +
                [(lo - 0.15 * math.cos(a), y - 0.15 * math.sin(a)) for a in ring], closed=True, fill=True)
    into(name, group)
    layers.active = find(name)
    assert layer.parent_bone_set(bone=on) == DONE


def bone_of(rig_name, name):
    return next(b for b in find(rig_name).bones if b["name"] == name)


def turn(rig_name, name, by):
    find(rig_name).bone_set(name, angle=bone_of(rig_name, name)["setup_angle"] + by)


def arm(length, side="0.5"):
    fresh()
    rig("Body")
    bone("Body", "Hips", (0.0, -0.6), (0.0, 0.0))
    bone("Body", "Upper", (0.0, 0.0), (0.8, 0.0), parent="Hips")
    bone("Body", "Lower", (0.8, 0.0), (1.6, 0.0), parent="Upper")
    bar("up", 0.0, 0.8, "Body", "Upper")
    bar("low", 0.8, 1.6, "Body", "Lower")
    assert mask.joint_add(layers="up|low", crease="WHEN_BENT", length=length, side=side) == DONE
    doc.frame_current = 10
    turn("Body", "Lower", 1.9)


def crease():
    """Its points, the longest one's."""
    doc.frame_current = 11
    doc.frame_current = 10
    return max(oanim.data.joint_patches[0]["creases"], key=lambda c: sum(map(math.dist, c, c[1:])), default=[])


for length, side in (("0.8", "0.5"), ("0.6", "0.5"), ("0.6", "0.7"), ("1", "0.7")):
    for how in ("layer", "hips"):
        arm(length, side)
        plain = crease()
        body = find("Body")
        head = bone_of("Body", "Hips")["head"]
        assert len(plain) > 2
        sizes = [(0.25, 0.25), (0.5, 0.5), (4.0, 4.0), (1.0, 1.0)]
        # (By its hips a figure is sized along that bone and across it.)
        sizes += [(-1.0, 1.0), (-0.5, 0.5), (0.5, 1.5)] if how == "layer" else []
        for x, y in sizes:
            if how == "layer":
                body.scale_x, body.scale_y = x, y
                at = lambda p: (p[0] * x, p[1] * y)
            else:
                body.bone_set("Hips", scale=(x, y))
                at = lambda p: (head[0] + (p[0] - head[0]) * x, head[1] + (p[1] - head[1]) * y)
            now = crease()
            # (Its start is where the outline turns in, its end the crease's tip.)
            assert now, (length, how, x, y)
            off = math.dist(now[-1], at(plain[-1])) / min(abs(x), abs(y))
            print("joint patch sized:", how, length, side, (x, y), "its tip off by", round(off, 4))
            assert off < 0.004, (length, side, how, (x, y), now[-1], at(plain[-1]))

# At its own size, as long as ever: up to half the piece's width shorter the less Length it has.
reach = {}
for length in ("1", "0.5"):
    arm(length)
    reach[length] = sum(map(math.dist, crease(), crease()[1:]))
print("joint patch sized: at its own size", {k: round(v, 4) for k, v in reach.items()})
assert abs(reach["1"] - 0.2385) < 0.002 and abs(reach["0.5"] - 0.1635) < 0.002, reach

print("joint patch sized ok")
