"""Paste Pose Flipped with a bone layer for each hand: the left hand's pose goes onto the right hand's bones, whether the
bones have a side in their names or only their layers do."""
import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}
OTHER = {"_L": "_R", "_R": "_L"}


def named(name):
    return next(l for l in layers.all() if l.name == name)


def flipped(name):
    return name[:-2] + OTHER.get(name[-2:], name[-2:])


def bones_shown():
    out = {}
    for layer in layers.all():
        if layer.type == "BONE":
            for b in layer.bones:
                out[layer.name, b["name"]] = [tuple(layer.to_document(b[k])[:2]) for k in ("head", "tail")]
    return out


def rig(side):
    """An arm each side, and a hand's bones in a layer of their own on the left one, mirrored onto the right."""
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.auto_key = True
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Rig"
    for name, s in (("Arm_L", 1), ("Arm_R", -1)):
        assert ops.armature.bone_add(name=name, head_x=str(s), head_y="0", tail_x=str(2 * s), tail_y="0", parent="") == DONE
        ops.armature.select_none()
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Hand_L"
    hand = named("Hand_L")
    if hand.parent is None or hand.parent.name != "Rig":
        assert ops.layer.move_to_group(group=str(named("Rig").id)) == DONE
    layers.active = named("Hand_L")
    finger = "Finger" + side
    assert ops.armature.bone_add(name=finger, head_x="2", head_y="0", tail_x="2.5", tail_y="0", parent="") == DONE
    ops.armature.select_none()
    assert ops.armature.bone_parent_set(bone=finger, parent="Arm_L", parent_layer=str(named("Rig").id)) == DONE
    layers.active = named("Hand_L")
    for layer in layers.all():
        layer.selected = layer.name == "Hand_L"
    assert ops.layer.symmetrize() == DONE
    doc.frame_current = 10
    named("Hand_L").bone_set(finger, angle=0.7)
    named("Rig").bone_set("Arm_L", angle=0.4)
    return finger


for side in ("_L", ""):
    # Everything picked: each side takes the other's.
    finger = rig(side)
    layers.active = named("Rig")
    ops.armature.select_all()
    for name in ("Hand_L", "Hand_R"):
        for b in named(name).bones:
            named(name).select_bone(b["name"], extend=True)
    layers.active = named("Rig")
    was = bones_shown()
    assert ops.pose.copy() == DONE
    doc.frame_current = 20
    assert ops.pose.paste_flipped() == DONE
    for (layer, bone), places in bones_shown().items():
        for (x, y), (ox, oy) in zip(places, was[flipped(layer), flipped(bone)]):
            assert abs(x + ox) < 3e-3 and abs(y - oy) < 3e-3, (side, layer, bone, places)

    # The left finger alone: the right one takes its turn, the left stays.
    finger = rig(side)
    layers.active = named("Hand_L")
    ops.armature.select_none()
    named("Hand_L").select_bone(finger)
    assert ops.pose.copy() == DONE
    doc.frame_current = 20
    held = bones_shown()["Hand_L", finger]
    assert ops.pose.paste_flipped() == DONE
    right = named("Hand_R").bones[0]
    assert abs(right["angle"]) > 0.3 or abs(abs(right["angle"]) - 3.14159) > 0.3, right["angle"]
    now = bones_shown()
    assert max(abs(a - b) for p, q in zip(held, now["Hand_L", finger]) for a, b in zip(p, q)) < 1e-4, (side, "the left stays")
    (hx, hy), (tx, ty) = now["Hand_R", right["name"]]
    # (On an arm lying flat: the finger up and out by its .7 alone.)
    assert abs((tx - hx) + 0.5 * 0.76484) < 3e-3 and abs((ty - hy) - 0.5 * 0.64422) < 3e-3, (side, "the right takes it", now)

print("paste flipped onto a partner: ok")
