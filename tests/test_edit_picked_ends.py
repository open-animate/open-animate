"""Edit on frame 0, several bone ends picked along one arm: G, S and the Transform Bones box take each picked end where the move
sends it, however the bones it hangs from turn to follow theirs, and every other end stays. Connected bones and loose ones, a hand in a
bone group inside (turned and sized too), and Mirror X.

Run with:  OpenAnimate --background --python tests/test_edit_picked_ends.py
"""
import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}


def named(name):
    return next(l for l in layers.all() if l.name == name)


def rig(connected, inside, mirror):
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.frame_current = True, 0
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Arm"
    if inside:
        assert ops.layer.new_bone() == DONE
        layers.active.name = "Hand"
        if layers.active.parent is None or layers.active.parent.name != "Arm":
            assert ops.layer.move_to_group(group=str(named("Arm").id)) == DONE
    gap = 0.0 if connected else 0.1
    for s, k in (("_L", 1), ("_R", -1)):
        for name, head, tail, parent in (("up", (.5, 0), (1.5, 0), ""), ("fore", (1.5 + gap, 0), (2.5, .2), "up"),
                                         ("hand", (2.6, .2), (3.1, .1), "fore")):
            own = named("Hand" if inside and name == "hand" else "Arm")
            layers.active = own
            a, b = [(x * k, y) for x, y in (head, tail)]
            assert ops.armature.bone_add(name=name + s, head_x=str(a[0]), head_y=str(a[1]), tail_x=str(b[0]), tail_y=str(b[1]),
                                         parent=parent + s if parent and own.name == "Arm" else "") == DONE
            if own.name == "Hand":
                assert ops.armature.bone_parent_set(bone=name + s, parent=parent + s, parent_layer=str(named("Arm").id)) == DONE
            ops.armature.select_none()
        if connected:
            layers.active = named("Arm")
            assert ops.armature.bone_relations_set(bone="fore" + s, connected="1") == DONE
    for l in layers.all():
        if l.type == "BONE":
            ops.layer.mirror_x_set(layer=str(l.id), on="1" if mirror else "0")
    if inside == "turned":
        named("Hand").rotation = 30.0
        named("Hand").scale_x = named("Hand").scale_y = 1.5
    layers.active = named("Arm")
    ops.armature.select_none()


def ends():
    return {(b["name"], e): tuple(l.to_document(b[e][:2])) for l in layers.all() if l.type == "BONE" for b in l.bones
            for e in ("head", "tail")}


def about(x, y, turn=0.0, size=1.0, move=(0.0, 0.0)):
    c, s = math.cos(math.radians(turn)) * size, math.sin(math.radians(turn)) * size
    return lambda p: (x + c * (p[0] - x) - s * (p[1] - y) + move[0], y + s * (p[0] - x) + c * (p[1] - y) + move[1])


# What is picked, and the ends that makes picked: (bone, part) and the ends.
PICKS = {
    "forearm": ([("fore", {})], ["fore.head", "fore.tail"]),
    "wrist": ([("fore", {"part": "TAIL"})], ["fore.tail"]),
    "elbow and wrist": ([("up", {"part": "TAIL"}), ("fore", {"part": "TAIL"})], ["up.tail", "fore.tail"]),
    "elbow and finger tip": ([("up", {"part": "TAIL"}), ("hand", {"part": "TAIL"})], ["up.tail", "hand.tail"]),
    "elbow and hand": ([("up", {"part": "TAIL"}), ("hand", {})], ["up.tail", "hand.head", "hand.tail"]),
    "shoulder and finger tip": ([("up", {"part": "HEAD"}), ("hand", {"part": "TAIL"})], ["up.head", "hand.tail"]),
}
MOVES = {
    "G": (lambda: ops.armature.translate(move_x=".2", move_y=".3"), about(0, 0, move=(.2, .3))),
    "box moved": (lambda: ops.armature.transform(move_x=".2", move_y=".3"), about(0, 0, move=(.2, .3))),
    "box turned": (lambda: ops.armature.transform(angle="90", origin_x="2", origin_y="0"), about(2, 0, 90)),
    "box sized": (lambda: ops.armature.transform(scale_x="1.4", scale_y="1.4", origin_x="2", origin_y="0"), about(2, 0, 0, 1.4)),
    "S": (lambda: ops.armature.resize(scale="1.5"), None),
}
bad = []
for connected in (True, False):
    for inside in ("", "inside", "turned"):
        for mirror in (False, True) if inside != "turned" else (False,):
            for pick, (bones, picked) in PICKS.items():
                for move, (go, way) in MOVES.items():
                    hand = any(b == "hand" for b, _ in bones)
                    if inside and hand and move.startswith("box"):
                        continue  # (The box is around one bone layer's bones.)
                    rig(connected, inside, mirror)
                    for name, part in bones:
                        named("Hand" if inside and name == "hand" else "Arm").select_bone(name + "_L", extend=True, **part)
                    was = ends()
                    goes = {(e.split(".")[0] + "_L", e.split(".")[1]) for e in picked}
                    # (A connected bone's base is its parent's tip.)
                    if connected and goes & {("up_L", "tail"), ("fore_L", "head")}:
                        goes |= {("up_L", "tail"), ("fore_L", "head")}
                    assert go() == DONE
                    now = ends()
                    if way is None:
                        # From the middle S has: what keeps every picked end half as far again from it.
                        a = next(iter(sorted(goes)))
                        mid = [(1.5 * w - n) / .5 for w, n in zip(was[a], now[a])]
                        way = about(*mid, 0, 1.5)
                    for at, p in was.items():
                        want = way(p) if at in goes else p
                        if at[0].endswith("_R") and mirror:
                            x, y = was[(at[0][:-1] + "L", at[1])]
                            m = way((x, y)) if (at[0][:-1] + "L", at[1]) in goes else (x, y)
                            want = (-m[0], m[1])
                        if math.dist(want, now[at]) > 2e-3:
                            bad.append((connected, inside, mirror, pick, move, at, "off", round(math.dist(want, now[at]), 3)))
assert not bad, (len(bad), bad[:6])
print("edit picked ends: ok")
