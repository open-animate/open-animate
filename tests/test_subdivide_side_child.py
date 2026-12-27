"""Subdivide with bones hung beside the bone: one that keeps its distance from the lower end stays on the first piece,
whose end that is, and shows where it did where the bone is stretched. The others go to the last piece.

Run with:  OpenAnimate --background --python tests/test_subdivide_side_child.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}


def rig():
    return next(l for l in layers.all() if l.type == "BONE")


def bone(name):
    return next(b for b in rig().bones if b["name"] == name)


def look(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def add(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]),
                                 tail_y=repr(tail[1]), parent=parent) == FIN
    ops.armature.select_none()


SIDE = ("Low", "High", "Spread", "Tip")
for cuts in (1, 3):
    last = "Pole.%03d" % cuts
    for scale in ((1.0, 1.4), (1.0, 0.7), (1.3, 1.0)):
        assert ops.wm.read_homefile(confirmed="1") == FIN
        doc.auto_key = True
        ops.layer.new_bone()
        add("Pole", (0, 0), (0, 1))
        add("Low", (-0.3, 0.1), (-0.8, 0.1), "Pole")
        add("High", (0.3, 0.95), (0.8, 0.9), "Pole")
        add("Spread", (0.2, 0.2), (0.5, 0.3), "Pole")
        assert ops.armature.bone_relations_set(bone="Spread", keep_end_distance="0") == FIN
        add("Tip", (0, 1), (0.1, 1.4), "Pole")
        assert ops.armature.bone_relations_set(bone="Tip", connected="1") == FIN
        doc.frame_current = 20
        rig().bone_set("Pole", scale=scale)
        rig().bone_set("Low", angle=bone("Low")["angle"] + 0.4)
        look(20)
        was = {n: (bone(n)["head"], bone(n)["tail"]) for n in SIDE}
        doc.frame_current = 0
        rest = {n: (bone(n)["head"], bone(n)["tail"]) for n in SIDE}
        rig().select_bone("Pole")
        assert ops.armature.subdivide(number_cuts=str(cuts)) == FIN
        assert bone("Low")["parent"] == "Pole", bone("Low")["parent"]
        for n in ("High", "Spread", "Tip"):
            assert bone(n)["parent"] == last, (n, bone(n)["parent"])
        assert bone("Tip")["connected"]
        for frame, places in ((0, rest), (20, was)):
            look(frame)
            # (Sized across, what hangs from the last piece goes with that piece.)
            for n in SIDE if scale[0] == 1.0 or frame == 0 else ("Low",):
                off = max(math.dist(p, q) for p, q in zip(places[n], (bone(n)["head"], bone(n)["tail"])))
                assert off < 1e-4, (cuts, scale, frame, n, off)
print("test_subdivide_side_child: OK")
