"""Paste Pose Flipped with a bone layer for each hand: the left hand's pose goes onto the right hand's bones, whether the
bones have a side in their names or only their layers do."""
import math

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
    # (Moved too: which way it went on the page is through both hands' setups.)
    x, y = named("Hand_L").bones[0]["position"]
    named("Hand_L").bone_set(finger, angle=0.7, position=(x + 0.2, y + 0.35))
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

# --- Two characters of the same names: the drawing's points go to its own other side, not the other character's, whether the two sides lie side by side or in a group each ------------------------
for grouped in (False, True):
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current, doc.auto_key, doc.auto_freeze_keys = 0, True, False
    ops.layer.new_bone()
    layers.active.name = "Man"
    man = layers.active.id
    by_id = lambda i: next(l for l in layers.all() if l.id == i)
    for name, side in (("Eye_L", 1), ("Eye_R", -1)):
        layers.active = by_id(man)
        ops.layer.new()
        layers.active.name = name
        layers.active.edit_with_bones = True
        layers.active.add_curve([(side * .2, 1), (side * .6, 1), (side * .6, 1.4), (side * .2, 1.4)], closed=True, fill=True)
        if layers.active.parent is None:
            assert ops.layer.move_to_group(group=str(man)) == DONE
        if grouped:
            eye = layers.active.id
            for l in layers.all():
                l.selected = l.id == eye
            assert ops.layer.group() == DONE
            layers.active = by_id(eye)
            assert layers.active.parent.id != man and layers.active.parent.parent.id == man
    for l in layers.all():
        l.selected = l.id == man
    layers.active = by_id(man)
    assert ops.layer.duplicate() == DONE
    inside = {}
    for l in layers.all():
        if l.name[:4] == "Eye_":
            inside.setdefault((l.parent.parent if grouped else l.parent).id, {})[l.name[:5]] = l.id
    assert len(inside) == 2, inside
    for mine, eyes in inside.items():
        for l in layers.all():
            l.selected = l.id == mine
            if l.type == "VECTOR":
                l.select_points([])
        doc.frame_current = 10
        by_id(eyes["Eye_L"]).set_point(1, (.9, 1.1))
        layers.active = by_id(mine)
        by_id(eyes["Eye_L"]).select_points([0, 1, 2, 3])
        assert ops.pose.copy() == DONE
        doc.frame_current = 30
        shown = lambda i: [tuple(round(c, 3) for c in p[:2]) for p in by_id(i).shown()[0]]
        others = [i for e in inside.values() if e is not eyes for i in e.values()]
        right, rest = shown(eyes["Eye_R"]), [shown(i) for i in others]
        assert ops.pose.paste_flipped() == DONE
        assert [shown(i) for i in others] == rest, "the other character is left alone"
        assert shown(eyes["Eye_R"]) != right and math.dist(shown(eyes["Eye_R"])[1], (-.9, 1.1)) < 2e-3, shown(eyes["Eye_R"])
        assert ops.ed.undo() == DONE

print("paste flipped onto a partner: ok")
