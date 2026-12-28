"""Shift D on a bone connected to one that isn't picked: the copy keeps that parent but isn't joined to its tip, so moving the copy
leaves the originals where they are, at rest and posed. One whose parent is copied with it stays connected, to that copy.

Run with:  OpenAnimate --background --python tests/test_duplicate_connected.py
"""
import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}
CHAIN = ("up", "fore", "hand")


def rig(inside, mirror):
    """Two arms, each a connected chain of three; `inside`: in a bone layer inside another. Posed on frame 10."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.frame_current = True, 0
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Outer" if inside else "Arms"
    if inside:
        outer = layers.active
        assert ops.armature.bone_add(name="base", head_x="0", head_y="-1", tail_x="0", tail_y="-.5") == DONE
        ops.armature.select_none()
        assert ops.layer.new_bone() == DONE
        layers.active.name = "Arms"
        if layers.active.parent is None:
            assert ops.layer.move_to_group(group=str(outer.id)) == DONE
    arms = next(l for l in layers.all() if l.name == "Arms")
    layers.active = arms
    for side, k in (("_L", 1), ("_R", -1)):
        at = [(.2 * k, 0), (.8 * k, .3), (1.4 * k, .1), (1.7 * k, .1)]
        for i, name in enumerate(CHAIN):
            assert ops.armature.bone_add(name=name + side, head_x=str(at[i][0]), head_y=str(at[i][1]), tail_x=str(at[i + 1][0]),
                                         tail_y=str(at[i + 1][1]), parent=CHAIN[i - 1] + side if i else "") == DONE
            ops.armature.select_none()
            if i:
                assert ops.armature.bone_relations_set(bone=name + side, connected="1") == DONE
    ops.layer.mirror_x_set(layer=str(arms.id), on="1" if mirror else "0")
    doc.frame_current = 10
    for b in arms.bones:
        arms.bone_set(b["name"], angle=b["angle"] + .3)
    doc.frame_current = 0
    ops.armature.select_none()
    return arms


def places(arms):
    """Both ends of every bone, at rest and on frame 10."""
    out = {}
    for frame in (0, 10):
        doc.frame_current = frame
        for b in arms.bones:
            out.setdefault(b["name"], []).extend((b["head"][:2], b["tail"][:2]))
    doc.frame_current = 0
    return out


def off(a, b):
    return max(math.dist(p, q) for p, q in zip(a, b))


for inside in (False, True):
    for mirror in (False, True):
        for picked in (("fore",), ("hand",), ("fore", "hand"), ("up", "fore"), CHAIN):
            for keyframes in "01":
                for later in (False, True):
                    what = (inside, mirror, picked, keyframes, later)
                    arms = rig(inside, mirror)
                    was = places(arms)
                    for name in picked:
                        arms.select_bone(name + "_L", extend=name != picked[0])
                    # (Moved with the copying, or by itself after.)
                    move = {"move_x": "0", "move_y": "0"} if later else {"move_x": ".3", "move_y": "-.4"}
                    assert ops.armature.duplicate_move(keyframes=keyframes, **move) == DONE, what
                    if later:
                        new = [b["name"] for b in arms.bones if b["name"] not in was]
                        now = places(arms)
                        rest = {n: was[old + "_L"][:2] for n, old in zip(new, picked)}
                        assert all(off(now[n][:2], rest[n]) < 1e-5 for n in new), (what, "copied where it was")
                        assert ops.armature.translate(move_x=".3", move_y="-.4") == DONE, what
                    now = places(arms)
                    new = [b for b in arms.bones if b["name"] not in was]
                    assert len(new) == len(picked), (what, [b["name"] for b in new])
                    for name in was:
                        assert off(was[name], now[name]) < 1e-5, (what, name, "moved by", off(was[name], now[name]))
                    copies = {old: b for old, b in zip(picked, new)}
                    for old, b in copies.items():
                        up = CHAIN[CHAIN.index(old) - 1] if old != "up" else ""
                        with_it = up in copies
                        assert b["parent"] == (copies[up]["name"] if with_it else up and up + "_L"), (what, old, b["parent"])
                        assert bool(b["connected"]) == with_it, (what, old, "connected", b["connected"])
                        moved = [(x + .3, y - .4) for x, y in was[old + "_L"][:2]]
                        assert off(now[b["name"]][:2], moved) < 1e-4, (what, old, now[b["name"]][:2], moved)
print("duplicate connected: ok")
