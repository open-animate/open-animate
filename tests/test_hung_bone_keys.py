"""A keyed bone in a bone group turned, stretched one way or flipped, hung from a bone around it or let go of: what its keys move and
turn it is what they did, its bent path and the bend it rests in too, on every keyed frame.

Run with:  OpenAnimate --background --python tests/test_hung_bone_keys.py
"""
import math

import oanim

ops, layers, doc, wm = oanim.ops, oanim.data.layers, oanim.data.document, oanim.wm
DONE = {"FINISHED"}


def bone(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent=parent) == DONE


def scene(size, rotation=0, turned=True, control=False):
    """A bone moved (and turned) over frames 5, 12 and 20 in a bone group inside another's, with a child."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current = 0
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Body"
    bone("hips", (.1, -.6), (0, 0))
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Arm"
    if layers["Arm"].id not in [c.id for c in layers["Body"].children]:
        assert ops.layer.move_to_group(group=str(layers["Body"].id)) == DONE
    layers["Arm"].scale_x, layers["Arm"].scale_y = size
    layers["Arm"].rotation = rotation
    layers.active = layers["Arm"]
    bone("up", (.6, .1), (1.1, .3))
    bone("lo", (1.1, .3), (1.5, .2), "up")
    rest = next(b for b in layers["Arm"].bones if b["name"] == "up")
    for frame, x, y in ((5, .3, 0), (12, .5, .4), (20, -.2, .1)):
        doc.frame_current = frame
        keyed = {"position": (rest["position"][0] + x, rest["position"][1] + y)}
        if turned:
            keyed["angle"] = rest["angle"] + x
        layers["Arm"].bone_set("up", **keyed)
        doc.frame_current = frame + 1
    if control:
        hand = dict(layer=str(layers["Arm"].id), bone="up")
        doc.frame_current = 8
        layers["Arm"].select_bone("up")
        doc.motion_paths = doc.path_all = True
        ops.wm.tool_motion_path()
        assert ops.anim.motion_path_control_add(frame="8", **hand) == DONE
        c = wm.motion_path_controls()[0]
        assert ops.anim.motion_path_control_move(frame=str(c["end"]), index="0", x=str(c["at"][0] + .2), y=str(c["at"][1] - .3),
                                                 **hand) == DONE
    doc.frame_current = 0
    layers.active = layers["Arm"]


def shown(frames, ends=("head", "tail"), names=("up", "lo")):
    out = []
    for frame in frames:
        doc.frame_current = frame
        for b in sorted(layers["Arm"].bones, key=lambda b: b["name"]):
            if b["name"] in names:
                out += [layers["Arm"].to_document(b[e][:2]) for e in ends]
    doc.frame_current = 0
    return out


def off(a, b):
    return max(math.dist(p, q) for p, q in zip(a, b))


KEYS = (0, 5, 12, 20)
HANG = dict(bone="up", parent="hips")

# --- Moves in a group stretched one way: where they took it, and back when it lets go ---
for size, rotation in (((1.8, 1), 0), ((1, .6), 30), ((1.5, 1.5), 20)):
    scene(size, rotation, turned=False)
    was = shown(KEYS, ends=("head",), names=("up",))
    assert ops.armature.bone_parent_set(parent_layer=str(layers["Body"].id), **HANG) == DONE
    assert off(was, shown(KEYS, ends=("head",), names=("up",))) < 1e-3, ("hung", size, rotation)
    assert ops.armature.bone_parent_set(bone="up", parent="") == DONE
    assert off(was, shown(KEYS, ends=("head",), names=("up",))) < 1e-3, ("let go", size, rotation)

# --- In a flipped group its turns go the way they did, its child's too ---
for size in ((-1, 1), (1, -1), (-1, -1)):
    scene(size)
    was = shown(range(21))
    assert ops.armature.bone_parent_set(parent_layer=str(layers["Body"].id), **HANG) == DONE
    assert off(was, shown(range(21))) < 1e-3, ("hung", size)
    assert ops.armature.bone_parent_set(bone="up", parent="") == DONE
    assert off(was, shown(range(21))) < 1e-3, ("let go", size)

# --- A bent path keeps its shape between the keys ---
scene((2, 2), turned=False, control=True)
was = shown(range(21))
assert ops.armature.bone_parent_set(parent_layer=str(layers["Body"].id), **HANG) == DONE
assert off(was, shown(range(21))) < 1e-3, "a bent path"

# --- Its bone group taken out on a posed frame: the pose shown stays, and the keys' ---
for size, turned in (((-1, 1), True), ((1.8, 1), False)):
    scene(size, turned=turned)
    assert ops.armature.bone_parent_set(parent_layer=str(layers["Body"].id), **HANG) == DONE
    ends = ("head", "tail") if turned else ("head",)
    was = shown(KEYS, ends=ends, names=("up",))
    doc.frame_current = 12
    assert ops.layer.move_to_group(group="0") == DONE
    now = [layers["Arm"].to_document(b[e][:2]) for b in layers["Arm"].bones if b["name"] == "up" for e in ends]
    assert off(was[2 * len(ends):3 * len(ends)], now) < 1e-3, ("taken out, the frame shown", size)
    assert off(was, shown(KEYS, ends=ends, names=("up",))) < 1e-3, ("taken out", size)

print("hung bone keys: ok")
