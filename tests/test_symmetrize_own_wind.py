"""Layer Symmetrize of a bone group whose spring has a wind of its own: the copy's wind blows the other way across, its keys too, as Bone
Symmetrize makes it.

Run with:  OpenAnimate --background --python tests/test_symmetrize_own_wind.py
"""
import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}


def tips(name):
    out = []
    for f in (0, 6, 12, 20):
        doc.frame_current = f
        out.append(layers[name].to_document(layers[name].bones[0]["tail"][:2]))
    return out


def spring(name):
    return next(c for c in layers[name].bone_constraints("H") if c["type"] == "DYNAMICS")


for keyed in (False, True):
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.frame_current = True, 0
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Hair_L"
    assert ops.armature.bone_add(name="H", head_x=".5", head_y="1", tail_x=".5", tail_y="0", parent="") == DONE
    assert ops.armature.constraint_add(bone="H", type="DYNAMICS") == DONE
    layers["Hair_L"].bone_constraint_set("H", 0, own_wind=True, wind=3.0, wind_direction=0.3)
    if keyed:
        path = 'bones["H"].constraints[0].wind_direction'
        layers["Hair_L"].keyframe_insert(path, 0)
        doc.frame_current = 10
        layers["Hair_L"].bone_constraint_set("H", 0, wind_direction=1.2)
        layers["Hair_L"].keyframe_insert(path, 10)
        doc.frame_current = 0
    ops.layer.select_none()
    layers.active = layers["Hair_L"]
    assert ops.layer.symmetrize() == DONE
    winds = []
    for doc.frame_current in (10, 5, 0):
        winds.append(spring("Hair_L")["wind_direction"])
        assert abs(math.remainder(spring("Hair_R")["wind_direction"] + winds[-1] - math.pi, 2 * math.pi)) < 1e-5, winds
    assert len({round(w, 3) for w in winds}) == (3 if keyed else 1), winds
    left, right = tips("Hair_L"), tips("Hair_R")
    assert max(math.dist(left[0], p) for p in left) > .05, "the wind moves it"
    off = max(math.dist((-x, y), q) for (x, y), q in zip(left, right))
    assert off < 1e-4, (keyed, off, left, right)

print("symmetrize own wind: ok")
