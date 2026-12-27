"""Symmetrize copies from the layer, points or bones it is run on: a layer named for a side makes (or remakes) its
other side wherever the two are on the page, with both of a pair picked the active one gives, and only what has no side
is left a direction to pick.

Run with:  OpenAnimate --background --python tests/test_symmetrize_by_side.py
"""

import oanim

ops, layers, wm = oanim.ops, oanim.data.layers, oanim.wm
FIN = {'FINISHED'}


def close(a, b, eps=1e-4):
    return all(abs(x - y) < eps for x, y in zip(a, b))


def find(name):
    return next(l for l in layers.all() if l.name == name)


def new(name, points):
    ops.layer.new()
    l = layers.active
    l.name = name
    l.add_curve(points, closed=True, fill=True)
    return l


def shown(name):
    l = find(name)
    return sorted(tuple(round(v, 4) + 0.0 for v in l.to_document(p)) for p in l.evaluated()[0])


def flipped(points):
    return sorted((round(-x, 4) + 0.0, y) for x, y in points)


def fresh():
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0


def pick(active, *others):
    for l in layers.all():
        l.selected = l.name in (active, *others)
    layers.active = find(active)


def last(name):
    op = wm.last_operation()
    assert op is not None and op[0] == name, op
    return op[1]


SMALL = [(0.4, 0.0), (0.6, 0.0), (0.5, 0.3)]
TALL = [(-0.4, 0.0), (-0.6, 0.0), (-0.5, 0.8)]

# --- Layers: the active one gives, on whichever side of the page ----------------------------------------------------
for start, right_at in (("Fin_L", TALL), ("Fin_R", TALL)):
    fresh()
    new("Fin_L", SMALL)
    new("Fin_R", right_at)
    pick(start)
    assert ops.mesh.select_all() == FIN  # an undo step with the shapes in it
    source = shown(start)
    assert ops.layer.symmetrize() == FIN
    other = "Fin_R" if start == "Fin_L" else "Fin_L"
    assert shown(start) == source and shown(other) == flipped(source), (start, shown(other))
    assert last("layer.symmetrize")["direction"] == "SIDE"
    # The panel's Animation runs it again the same way.
    assert wm.redo_last(animation="NONE") == "FINISHED"
    assert shown(start) == source and shown(other) == flipped(source), (start, "run again")

# One with no other side yet, left of the middle: made from it all the same.
fresh()
new("Wing_L", TALL)
pick("Wing_L")
assert ops.layer.symmetrize() == FIN
assert shown("Wing_R") == flipped(shown("Wing_L"))

# Both picked: the active one. A pair picked along with it goes the same way, and one picked alone makes its other side.
for active, gives, takes in (("Fin_L", "_L", "_R"), ("Fin_R", "_R", "_L")):
    fresh()
    new("Fin_L", SMALL)
    new("Fin_R", TALL)
    new("Gill_R", [(x, y - 2) for x, y in SMALL])
    new("Gill_L", [(x, y - 2) for x, y in TALL])
    new("Spot_L", [(x, y + 2) for x, y in SMALL])
    pick(active, "Fin_L", "Fin_R", "Gill_L", "Gill_R", "Spot_L")
    was = {n: shown(n) for n in ("Fin" + gives, "Gill" + gives, "Spot_L")}
    assert ops.layer.symmetrize() == FIN
    for n, points in was.items():
        assert shown(n) == points, (active, n)
        assert shown(oanim.utils.flip_name(n)) == flipped(points), (active, n)

# A drawing with no side picked along goes from the side the active one is on.
fresh()
new("Plate", [(-0.5, 0.0), (0.7, 0.1), (0.0, 1.0)])
new("Fin_R", TALL)
pick("Fin_R", "Plate")
assert ops.layer.symmetrize() == FIN
assert close(find("Plate").points[1][:2], (0.5, 0.0)), find("Plate").points[:2]

# With no side: Right to Left unless told, and the panel still offers the other way.
fresh()
new("Plate", [(-0.5, 0.0), (0.7, 0.1), (0.0, 1.0)])
pick("Plate")
assert ops.mesh.select_all() == FIN  # an undo step with the shapes in it
assert ops.layer.symmetrize() == FIN
assert close(find("Plate").points[0][:2], (-0.7, 0.1))
assert last("layer.symmetrize")["direction"] == "POSITIVE_TO_NEGATIVE"
assert wm.redo_last(direction="NEGATIVE_TO_POSITIVE") == "FINISHED"
assert close(find("Plate").points[1][:2], (0.5, 0.0))

# --- Points: the layer's own onto its partner ------------------------------------------------------------------------
def points_of(name):
    return [p[:2] for p in find(name).points]


for start in ("Fin_L", "Fin_R"):
    for swapped in (False, True):
        fresh()
        a = [(0.4, 0.0), (0.9, 0.0), (0.5, 0.3)]
        b = [(-0.4, 0.1), (-0.8, 0.0), (-0.5, 0.5)]
        new("Fin_L", b if swapped else a)
        new("Fin_R", a if swapped else b)
        layers.active = find(start)
        find(start).select_points(range(3))
        other = "Fin_R" if start == "Fin_L" else "Fin_L"
        source = points_of(start)
        assert ops.mesh.symmetrize() == FIN
        assert points_of(start) == source, (start, swapped)
        assert all(close(q, (-p[0], p[1])) for p, q in zip(source, points_of(other))), (start, swapped, points_of(other))
        assert last("mesh.symmetrize")["direction"] == "SIDE"

# A point past the middle is copied from the layer too, not taken from its partner's.
fresh()
new("Brow_L", [(-0.2, 1.0), (0.9, 1.0), (0.5, 1.3)])
new("Brow_R", [(0.1, 1.1), (-0.8, 1.0), (-0.5, 1.5)])
layers.active = find("Brow_L")
find("Brow_L").select_points(range(3))
source = points_of("Brow_L")
assert ops.mesh.symmetrize() == FIN
assert points_of("Brow_L") == source, points_of("Brow_L")
assert all(close(q, (-p[0], p[1])) for p, q in zip(source, points_of("Brow_R"))), points_of("Brow_R")

# --- Bones: the selected side makes the other ---------------------------------------------------------------------------
def rig(order):
    fresh()
    ops.layer.new_bone()
    for side in order:
        x, y = (1, 0) if side == "L" else (-2, 1)
        ops.armature.bone_add(name="fin_" + side, head_x=str(x), head_y=str(y), tail_x=str(x * 2), tail_y=str(y), parent="")
    return layers.active


def ends(r, name):
    b = next(b for b in r.bones if b["name"] == name)
    return tuple(b["head"]) + tuple(b["tail"])


L_WAS, R_WAS = (1, 0, 2, 0), (-2, 1, -4, 1)
mirror = lambda e: (-e[0], e[1], -e[2], e[3])
for order in ("LR", "RL"):
    for picked in (("fin_L",), ("fin_R",), ("fin_R", "fin_L"), ("fin_L", "fin_R")):
        r = rig(order)
        r.select_bone("")
        for name in picked:
            r.select_bone(name, extend=True)
        # The last one picked is the active bone.
        left = picked[-1] == "fin_L"
        assert ops.armature.symmetrize() == FIN
        want = L_WAS if left else mirror(R_WAS)
        assert close(ends(r, "fin_L"), want) and close(ends(r, "fin_R"), mirror(want)), (order, picked, ends(r, "fin_L"))
        assert last("armature.symmetrize")["direction"] == "SIDE"
    # None selected: all of them, _L to _R, and the panel can turn it round.
    r = rig(order)
    assert ops.armature.select_none() == FIN
    assert ops.armature.symmetrize() == FIN
    assert close(ends(r, "fin_R"), mirror(L_WAS)), (order, ends(r, "fin_R"))
    assert last("armature.symmetrize")["direction"] == "L_TO_R"
    assert wm.redo_last(direction="R_TO_L") == "FINISHED"
    r = layers.active
    assert close(ends(r, "fin_L"), mirror(R_WAS)) and close(ends(r, "fin_R"), R_WAS), (order, ends(r, "fin_L"))

print("symmetrize_by_side: ok")
