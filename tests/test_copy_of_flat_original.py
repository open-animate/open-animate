"""A live copy with a size, place and turn of its own whose original is flat (Scale X, Scale Y or both 0, on every frame or
growing from nothing): broken, or its original deleted, it keeps its own values, on frames
with keys, in an action, and with none, its original held by a bone or not. As small as it showed they would be gone.

Run with:  OpenAnimate --background --python tests/test_copy_of_flat_original.py
"""

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
FIN = {'FINISHED'}
FRAMES = (0, 3, 5, 10, 16)


def go(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def pick(layer):
    for other in layers.all():
        other.selected = other.id == layer.id
    layers.active = layer


def values(layer):
    out = {}
    for f in FRAMES:
        go(f)
        out[f] = (layer.scale_x, layer.scale_y, layer.location_x, layer.location_y, layer.rotation)
    go(0)
    return out


def scene(size, keyed, held):
    """A sail in a bone layer (`held`: by its bone), `size` on frame 0, and its live copy with values of its own: kept still,
    keyed, or in an action."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    go(0)
    doc.auto_key = True
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Boat"
    assert ops.armature.bone_add(name="Oar", head_x="2", head_y="0", tail_x="3", tail_y="0", parent="") == FIN
    assert ops.layer.new() == FIN
    layers.active.name = "Sail"
    layers["Sail"].add_curve([(0, 0), (0.4, 0), (0.3, 0.6)])
    if layers["Sail"].parent is None:
        assert ops.layer.move_to_group(group=str(layers["Boat"].id)) == FIN
    go(0)
    pick(layers["Sail"])
    assert ops.layer.make_reference() == FIN
    layers.active.name = "Copy"
    sail, copy, boat = layers["Sail"], layers["Copy"], layers["Boat"]
    if size == "grows":
        sail.scale_x = 0.0
        go(12)
        sail.scale_x = 1.0
        go(0)
    else:
        sail.scale_x, sail.scale_y = size

    def own():
        copy.scale_x, copy.scale_y, copy.location_x, copy.rotation = 1.4, 0.8, 0.6, 20.0

    if keyed == "action":
        pick(boat)
        boat.select_bone("Oar")
        assert ops.anim.action_new(name="Oar", action_bone="1") == FIN
        go(10)
        boat.bone_set("Oar", angle=1.0)
        go(5)
        own()
        go(0)
        assert ops.anim.action_set(name="") == FIN
        go(10)
        boat.bone_set("Oar", angle=1.0)
    elif keyed == "keys":
        go(5)
        own()
    else:
        own()
    go(0)
    if held:
        pick(sail)
        assert ops.layer.parent_bone_set(bone="Oar") == FIN
        go(0)
    return sail, copy


def broken(sail, copy):
    pick(copy)
    assert ops.layer.break_reference() == FIN
    return copy


def orphaned(sail, copy):
    pick(sail)
    assert ops.layer.delete() == FIN
    return copy


for size in ((0.0, 1.0), (1.0, 0.0), (0.0, 0.0), "grows"):
    for keyed in ("still", "keys", "action"):
        for held in (False, True):
            if held and size == "grows" and keyed == "action":
                # (Its original shows as the bone turns: the copy is keyed to go on showing where it did.)
                continue
            for way in (broken, orphaned):
                sail, copy = scene(size, keyed, held)
                was = values(copy)
                assert abs(was[5][0] - 1.4) < 1e-3, was
                left = way(sail, copy)
                case = size, keyed, "held" if held else "free", way.__name__
                assert left.type != "REFERENCE" and not left.reference_source, case
                now = values(left)
                off = {f: [round(v, 3) for v in now[f]] for f in FRAMES
                       if max(abs(a - b) for a, b in zip(was[f], now[f])) > 2e-3}
                assert not off, (case, off, was)

print("copy of flat original: ok")
