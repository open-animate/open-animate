"""A pinned leg with Cycle keys all through, on frame 0 and in the middle too: each plays the ones before it again right up to the next, so
the poses keyed there never show and the foot isn't drawn towards them. It stays on its pin: the leg's bones with the same keys or one
with fewer, the hips keyed with it or playing by themselves, in the leg's bone layer or one around it, and where a key cuts the
round short. And a leg that does come to its Cycle key goes to what that holds.

Run with:  OpenAnimate --background --python tests/test_pinned_leg_all_cycle.py
"""
import json
import math
import os
import tempfile
import zipfile

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}
END = 50
HIP, KNEE, FOOT = (.1, 0), (.3, -.8), (.1, -1.6)
LENGTH = math.dist(HIP, KNEE)


def named(name):
    return next(l for l in layers.all() if l.name == name)


def bone(name):
    return next(b for l in layers.all() if l.type == "BONE" for b in l.bones if b["name"] == name)


def on_pin(x, y):
    """The leg's turns with its foot where it is pinned, the hips (x, y) from where they rest."""
    hip = (HIP[0] + x, HIP[1] + y)
    reach, way = math.dist(hip, FOOT), math.atan2(FOOT[1] - hip[1], FOOT[0] - hip[0])
    up = way + math.acos(reach / 2 / LENGTH)
    knee = (hip[0] + LENGTH * math.cos(up), hip[1] + LENGTH * math.sin(up))
    low = math.atan2(FOOT[1] - knee[1], FOOT[0] - knee[0])
    turn_up = up - math.atan2(KNEE[1] - HIP[1], KNEE[0] - HIP[0])
    return turn_up, low - math.atan2(FOOT[1] - KNEE[1], FOOT[0] - KNEE[0]) - turn_up


def rig(around, keys, cycles, smooth_path=False):
    """`keys`: by frame, the hips' move (None: not keyed) and the two turns (None: that bone not keyed). `cycles`: by bone, the frames
    of its keys that are Cycle."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.frame_current, doc.frame_end = True, 0, END
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Body"
    own = "Leg" if around else "Body"
    if around:
        assert ops.layer.new_bone() == DONE
        layers.active.name = "Leg"
        if layers.active.parent is None:
            assert ops.layer.move_to_group(group=str(named("Body").id)) == DONE
    for layer, name, head, tail, parent in (("Body", "hips", (0, 0), (0, .6), ""), (own, "thigh", HIP, KNEE, "" if around else "hips"),
                                            (own, "shin", KNEE, FOOT, "thigh")):
        layers.active = named(layer)
        assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                     parent=parent) == DONE
        if around and name == "thigh":
            assert ops.armature.bone_parent_set(bone="thigh", parent="hips", parent_layer=str(named("Body").id)) == DONE
        ops.armature.select_none()
    layers.active = named(own)
    if not around:
        assert ops.armature.ik_base_add(bone="hips") == DONE
    assert ops.armature.ik_end_add(bone="shin") == DONE
    assert ops.armature.ik_pin_set(bone="shin", type="IK_END", to="SCENE") == DONE
    x, y = bone("hips")["position"]
    for frame, (move, *turns) in keys.items():
        doc.frame_current = frame
        if move:
            named("Body").bone_set("hips", position=(x + move[0], y + move[1]))
        for name, turn in zip(("thigh", "shin"), turns):
            if turn is not None:
                named(own).bone_set(name, angle=bone(name)["setup_angle"] + turn)
    doc.frame_current = 1
    for name, frames in cycles.items():
        layer = named("Body" if name == "hips" else own)
        layers.active = layer
        for frame in frames:
            ops.anim.keys_deselect_all()
            ops.anim.keys_select(layers=str(layer.id), path=f'bones["{name}"].{"position" if name == "hips" else "angle"}',
                                 frame_start=str(frame), frame_end=str(frame))
            assert ops.anim.keys_interpolation_set(interp="CYCLE") == DONE
    ops.anim.keys_deselect_all()
    if smooth_path:
        # As in a file whose foot's path was keyed before the leg's keys were set to Cycle.
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "leg.oanim")
            assert ops.wm.save_mainfile(filepath=path) == DONE
            with zipfile.ZipFile(path) as z:
                parts = {n: z.read(n) for n in z.namelist()}
            text = json.loads(parts["document.json"])
            top = text["document"]["layers"][0]
            layer = top["children"][0] if around else top
            for key in next(b for b in layer["bones"] if b["name"] == "shin")["constraints"][0]["path_keys"]:
                key["interp"] = "SMOOTH"
            parts["document.json"] = json.dumps(text).encode()
            with zipfile.ZipFile(path, "w") as z:
                for n, data in parts.items():
                    z.writestr(n, data)
            assert ops.wm.open_mainfile(filepath=path, confirmed="1") == DONE
    return named(own)


def off_pin(layer):
    out = {}
    for frame in range(0, END + 1):
        doc.frame_current = frame
        out[frame] = math.dist(layer.to_document(bone("shin")["tail"][:2]), FOOT)
    return max((round(far, 4), frame) for frame, far in out.items()), out


# Where the hips go; HERE: keyed where they rest.
A, B, C, HERE = (-.12, -.1), (.1, -.2), (.05, -.05), (1e-4, 0)
OFF = {10: (None, .4, -.6), 20: (None, -.3, None)}
CASES = {
    "at rest, one bone with fewer keys": (OFF, {"thigh": (0, 10, 20), "shin": (0, 10)}),
    "at rest, one frame": ({20: (None, .3, -.5)}, {"thigh": (0, 20), "shin": (0, 20)}),
    "the hips play by themselves": ({20: (A, *on_pin(*A))}, {"hips": (20,), "thigh": (0, 20), "shin": (0, 20)}),
    "the hips too, all along": ({8: (A, *on_pin(*A)), 20: (B, *on_pin(*B))},
                                {"hips": (0, 8, 20), "thigh": (0, 8, 20), "shin": (0, 8, 20)}),
    "a round cut short": ({10: (A, *on_pin(*A)), 15: (B, *on_pin(*B))}, {"hips": (10,), "thigh": (10,), "shin": (10,)}),
    "the second round cut short": ({10: (A, *on_pin(*A)), 27: (B, *on_pin(*B))}, {"hips": (10,), "thigh": (10,), "shin": (10,)}),
    "a last pose that never comes": ({8: (A, *on_pin(*A)), 24: (B, .4, .6)}, {"hips": (8, 24), "thigh": (8, 24), "shin": (8, 24)}),
    "the leg at rest, the hips moved away": ({16: (HERE, .2, .6), 20: (C, None, None)}, {"thigh": (0, 16), "shin": (0, 16)}),
    "a round in a round, cut short": ({8: (A, *on_pin(*A)), 15: (B, *on_pin(*B)), 27: (C, *on_pin(*C))},
                                      {"hips": (8, 15), "thigh": (8, 15), "shin": (8, 15)}),
    "the last key": ({10: (A, *on_pin(*A)), 20: (B, *on_pin(*B))}, {"hips": (20,), "thigh": (20,), "shin": (20,)}),
}
for around in (False, True):
    for name, (keys, cycles) in CASES.items():
        for smooth_path in (False, True):
            far, _ = off_pin(rig(around, keys, cycles, smooth_path))
            assert far[0] < .006, (around, name, smooth_path, "off its pin, on frame", far)
    # Coming to its Cycle key, though: the foot goes where that has it, and from there again.
    far, off = off_pin(rig(around, {20: (None, .3, -.5)}, {"thigh": (20,), "shin": (20,)}))
    want = math.dist(FOOT, (HIP[0] + sum(LENGTH * math.cos(a) for a in (math.atan2(-.8, .2) + .3, math.atan2(-.8, -.2) - .2)),
                            HIP[1] + sum(LENGTH * math.sin(a) for a in (math.atan2(-.8, .2) + .3, math.atan2(-.8, -.2) - .2))))
    assert off[19] > .8 * want > .1 and off[20] < .001 and abs(off[39] - off[19]) < .001, (around, want, off[19], off[20], off[39])

# The leg's keys alone play again, the hips staying where they went: the same whether the leg is in the hips' bone layer or in one inside
# it. As a round begins the leg is where its first key puts it from those hips, and goes on from there.
for frame in (10, 20):
    for hips in ((), (0,)):
        for smooth_path in (False, True):
            keys = {frame: (B, *on_pin(*B))}
            one, two = (off_pin(rig(around, keys, {"hips": hips, "thigh": (frame,), "shin": (frame,)}, smooth_path))[1]
                        for around in (False, True))
            begins = math.dist(B, (0, 0))
            assert abs(one[frame] - begins) < .001 and abs(one[2 * frame] - begins) < .001, (frame, hips, one[frame], one[2 * frame])
            apart = max((round(abs(one[f] - two[f]), 4), f) for f in one)
            assert apart[0] < .001, ("in a bone layer inside, off its pin by another amount", frame, hips, smooth_path, apart)

print("a pinned leg with Cycle keys all through: ok")
