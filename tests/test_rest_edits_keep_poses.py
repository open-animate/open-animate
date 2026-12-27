"""A bone made longer or shorter on frame 0 with Keep Poses: it keeps its posed length, and what hangs from it shows
where it did on the posed frames, connected or not, with Keep End Distance too, on frames between keys as well, and so
do bones hung from it in a bone group inside. And the
bones Symmetrize makes, and a layer's copy without its keys, get corner keys as any new bone's or layer's are.
A mask card converted there and back keeps its Reach keyed by hand only.

Run with:  OpenAnimate --background --python tests/test_rest_edits_keep_poses.py
"""

import math
import os
import tempfile

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}
PATH = os.path.join(tempfile.mkdtemp(), "rest.oanim")


def rig():
    return layers["Rig"]


def arm(connected, keep_end=False):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    at = 0.0
    for name, length, parent in (("Upper", 0.7, ""), ("Fore", 0.7, "Upper"), ("Hand", 0.4, "Fore")):
        assert ops.armature.bone_add(name=name, head_x=str(at), head_y="0", tail_x=str(at + length), tail_y="0",
                                     parent=parent) == FIN
        ops.armature.select_none()
        at += length
    for name in ("Fore", "Hand"):
        ops.armature.bone_relations_set(bone=name, connected="1" if connected else "0")
        ops.armature.bone_relations_set(bone=name, keep_end_distance="1" if keep_end else "0")
        assert next(b for b in rig().bones if b["name"] == name)["keep_end_distance"] == keep_end
    for frame, turn in ((12, 0.5), (20, -0.3)):
        doc.frame_current = frame
        rig().bone_set("Upper", angle=turn, scale=(1.0, 1.3 if frame == 20 else 1.0))
        rig().bone_set("Fore", angle=0.4)
        if not connected:
            rig().bone_set("Hand", position=(0.8, 0.1))
        ops.armature.select_all()
        assert ops.anim.keyframe_insert() == FIN
    doc.frame_current = 0
    ops.armature.select_none()


def posed():
    at = {}
    for f in (12, 20):
        doc.frame_current = f
        at[f] = {n: rig().bone_pose(n) for n in ("Upper", "Fore", "Hand")}
    doc.frame_current = 0
    return at


for connected in (True, False):
    for keep_end in (False, True):
        for what in ("longer", "shorter", "tip", "turned"):
            arm(connected, keep_end)
            was = posed()
            if what == "tip":
                rig().select_bone("Upper", part="TAIL")
                assert ops.armature.translate(move_x="0.3", move_y="0", keep_poses="1") == FIN
            elif what == "turned":
                rig().select_bone("Upper")
                assert ops.armature.rotate(angle="30", keep_poses="1") == FIN
            else:
                rig().select_bone("Upper")
                assert ops.armature.resize(scale="1.4" if what == "longer" else "0.6", keep_poses="1") == FIN
            now = posed()
            for f in was:
                for n in was[f]:
                    assert math.dist(was[f][n], now[f][n]) < 2e-3, (connected, keep_end, what, f, n, was[f][n], now[f][n])


# --- A bone group inside hung from the bone: its bones keep their poses by the same rule as the bone's own rig's. A bone
# --- whose position is keyed shows where it did; one with no position keys has no pose of its own there and goes with the
# --- setup, on the bone's longer or shorter way.
def hung(inside, keyed, keep_end, action):
    """Upper with Held hung loose from it, in a bone group inside or in its own rig."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    assert ops.armature.bone_add(name="Upper", head_x="0", head_y="0", tail_x="1", tail_y="0") == FIN
    ops.armature.select_none()
    if inside:
        assert ops.layer.new_bone() == FIN
        layers.active.name = "Inside"
        if layers["Inside"].parent is None:
            assert ops.layer.move_to_group(group=str(rig().id)) == FIN
    where = "Inside" if inside else "Rig"
    layers.active = layers[where]
    assert ops.armature.bone_add(name="Held", head_x="1", head_y="0", tail_x="1.4", tail_y="0.2",
                                 parent="" if inside else "Upper") == FIN
    if inside:
        assert ops.armature.bone_parent_set(bone="Held", parent="Upper", parent_layer=str(rig().id)) == FIN
    ops.armature.bone_relations_set(bone="Held", keep_end_distance="1" if keep_end else "0")
    layers.active = rig()
    if action:
        assert ops.anim.action_new(name="Reach") == FIN
    for frame, turn, size in ((12, 0.5, 1.1), (20, -0.3, 1.3)):
        doc.frame_current = frame
        rig().bone_set("Upper", angle=turn, scale=(1.0, size))
        if keyed:
            at = next(b for b in layers[where].bones if b["name"] == "Held")["position"]
            layers[where].bone_set("Held", position=(at[0] + 0.05, at[1] + 0.1))
    doc.frame_current = 0
    return where


def held_at(where, frame):
    doc.frame_current = frame
    layer = layers[where]
    b = next(b for b in layer.bones if b["name"] == "Held")
    at = [tuple(layer.to_document(b[end])) for end in ("head", "tail")]
    doc.frame_current = 0
    return at


moves = {}
for inside in (False, True):
    for keyed in (True, False):
        for keep_end in (False, True):
            for action in (False, True):
                where = hung(inside, keyed, keep_end, action)
                was = {f: held_at(where, f) for f in (12, 20)}
                if action:
                    assert ops.anim.action_set(name="") == FIN
                layers.active = rig()
                ops.armature.select_none()
                rig().select_bone("Upper", part="TAIL")
                assert ops.armature.translate(move_x="0.4", move_y="0", keep_poses="1") == FIN
                if action:
                    assert ops.anim.action_set(name="Reach") == FIN
                for f in was:
                    now = held_at(where, f)
                    off = max(math.dist(p, q) for p, q in zip(was[f], now))
                    if keyed:
                        assert off < 2e-3, ("hung", inside, keep_end, action, f, was[f], now)
                    else:
                        moves[inside, keep_end, action, f] = off
for (inside, *how), off in moves.items():
    assert abs(off - moves[(False, *how)]) < 2e-3, ("goes with the setup as the rig's own would", how, off)

# --- The other side Symmetrize makes: its keys go as straight as the ones they mirror, before it is saved too.
def sides(a, b, get):
    worst = 0.0
    for f in range(31):
        doc.frame_current = f
        p, q = get(a), get(b)
        worst = max(worst, math.dist((-p[0], p[1]), q[:2]))
    doc.frame_current = 0
    return worst


assert ops.wm.read_homefile(confirmed="1") == FIN
doc.auto_key = True
ops.layer.select_none()
assert ops.layer.new_bone() == FIN
layers.active.name = "Rig"
assert ops.armature.bone_add(name="Hand_L", head_x="1", head_y="0", tail_x="1.5", tail_y="0") == FIN
ops.armature.select_none()
rig().select_bone("Hand_L")
assert ops.armature.symmetrize() == FIN
for f, x, y in ((10, 1.6, 0.8), (20, 2.2, 0.4), (30, 1.0, 0.0)):
    doc.frame_current = f
    rig().bone_set("Hand_L", position=(x, y))
    rig().bone_set("Hand_R", position=(-x, y))
assert sides("Hand_L", "Hand_R", lambda n: rig().bone_pose(n)) < 1e-4, "Symmetrize's side curves"

# --- A layer's mirrored copy made without its animation: the keys it is given then go as the original's.
assert ops.wm.read_homefile(confirmed="1") == FIN
doc.auto_key = True
ops.layer.select_none()
assert ops.layer.new() == FIN
layers.active.name = "Eye_L"
layers.active.add_curve([(1, 0), (2, 0), (2, 1)], closed=True, fill=True)
assert ops.layer.symmetrize(animation="NONE") == FIN
for f, x, y in ((10, 0.6, 0.8), (20, 1.2, 0.4), (30, 0.0, 0.0)):
    doc.frame_current = f
    layers["Eye_L"].location_x, layers["Eye_L"].location_y = x, y
    layers["Eye_R"].location_x, layers["Eye_R"].location_y = -x, y
assert sides("Eye_L", "Eye_R", lambda n: (layers[n].location_x, layers[n].location_y)) < 1e-4, "the copy's keys curve"

# --- A mask card made an Alpha Mask and a Shape Mask again: its Reach is keyed by hand only, as any card's.
assert ops.wm.read_homefile(confirmed="1") == FIN
doc.auto_key = True
ops.layer.select_none()
assert ops.layer.new() == FIN
area = layers.active
area.add_curve([(0, 0), (1, 0), (1, 1), (0, 1)], closed=True, fill=True)
assert ops.layer.new() == FIN
art = layers.active
art.add_curve([(-1, 0.5), (2, 0.5)], closed=False, fill=False)
assert ops.mask.add(layer=str(art.id), sources=str(area.id)) == FIN
reach_keys = lambda: art.keyframes("masks[0].reach")
for kind in ("ALPHA", "SHAPE"):
    assert ops.mask.convert(layer=str(art.id), index="0", kind=kind) == FIN
doc.frame_current = 12
assert ops.mask.set(layer=str(art.id), index="0", end_lines="1", reach="0.5") == FIN
assert not reach_keys(), ("Reach keyed by itself", reach_keys())

print("Rest edits keep poses tests passed")
