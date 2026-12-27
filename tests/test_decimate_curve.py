"""The Select tool's Decimate Curve (mesh.decimate, in its right-click and Drawing menus): the
Density is the most points kept per 100 canvas pixels of line, the ones the line changes least without going first, so a
curve thins evenly and a bump keeps its points; unselected points stay, and a line already as sparse; a second run finds
nothing to do; Adjust Last Operation's Density runs it again live (a higher one puts back what a lower took out) and says
how many of how many went; it starts at the Density it last used (half what the points have, the first time); never on a
drawing with animation. The Dyntopo popover's Simplify (sculpt.simplify) gets the count too.

Run with:  OpenAnimate --background --python tests/test_decimate_curve.py
"""

import math

import oanim

doc = oanim.data.document
layers = oanim.data.layers
ops = oanim.ops
wm = oanim.wm

doc.auto_key = False
PIXEL = 2.0 / doc.height


def density(segments, length):
    """The Density a line `length` units long has with that many segments."""
    return segments / (length / PIXEL / 100.0)


def line(pts, closed=False):
    ops.layer.new()
    l = layers.active
    l.key_whole_drawing = False
    for other in layers:
        other.selected = other.id == l.id
    layers.active = l
    l.add_curve(pts, closed=closed)
    ops.mesh.select_none()
    return l


def xs(l):
    return sorted(round(p[0], 4) for p in l.points)


# --- The first time, half the density the selected points have; unselected points stay ------------------------------------------------
straight = line([(x * 0.25, 0.0) for x in range(17)])
straight.select_points(list(range(4, 13)))
assert ops.mesh.decimate() == {'FINISHED'}
assert wm.last_operation()[0] == "mesh.decimate"
# (135 pixels between points.)
assert abs(float(wm.last_operation()[1]["density"]) - density(4, 1.0) / 2) < 0.005, wm.last_operation()
kept = xs(straight)
unselected = [round(x * 0.25, 4) for x in list(range(4)) + list(range(13, 17))]
assert all(x in kept for x in unselected), ("an unselected point went", kept)
# 9 selected, with 10 segments between the points either side: 5 of those are left.
assert len(kept) == 17 - 5, ("half as many segments", kept)
assert wm.last_operation_note() == "5 of 9 points removed", wm.last_operation_note()
ops.ed.undo()
assert len(straight.points) == 17

straight.select_points(list(range(4, 13)))
assert ops.mesh.decimate(density=str(density(4, 1.0))) == {'FINISHED'}
assert len(straight.points) == 17, "as dense as asked already"
assert wm.last_operation_note() == "Already this sparse", wm.last_operation_note()
assert ops.mesh.decimate(density="0") == {'FINISHED'}
assert len(straight.points) == 17 - 9, ("Density 0 takes out every selected point it may", xs(straight))
straight.select_points(list(range(8)))
assert ops.mesh.decimate(density="-1") == {'CANCELLED'}

# --- Lines drawn with different numbers of points come out alike, and a second run changes nothing ---------------------
def wave(count, turns=1.0):
    return line([(x / (count - 1) * 2.0, 0.2 * math.sin(x / (count - 1) * 2.0 * math.pi * turns)) for x in range(count)])


counts = []
for count in (81, 41, 21):
    w = wave(count)
    w.select_points(list(range(count)))
    assert ops.mesh.decimate(density="1") == {'FINISHED'}
    counts.append(len(w.points))
    w.select_points(list(range(len(w.points))))
    assert ops.mesh.decimate(density="1") == {'FINISHED'}
    assert len(w.points) == counts[-1], ("a second run took more out", count, counts, len(w.points))
print("81, 41 and 21 points at Density 1:", counts)
assert max(counts) - min(counts) <= 1 and counts[0] < 21, counts
sparse = wave(5)
sparse.select_points(list(range(5)))
assert ops.mesh.decimate(density="1") == {'FINISHED'}
assert len(sparse.points) == 5, "already sparser"

# Two stretches of one line, each by its own length: the short one isn't emptied for the long one, twice alike.
two = line([(x * 0.05, 0.0) for x in range(41)])
two.select_points(list(range(2, 9)) + list(range(15, 38)))
assert ops.mesh.decimate(density=str(density(20, 2.0) / 2)) == {'FINISHED'}
once = xs(two)
assert sum(1 for x in once if 0.09 < x < 0.41) == 1, ("8 segments to 2", once)
assert sum(1 for x in once if 0.74 < x < 1.86) == 5, ("24 to 6", once)
two.select_points([i for i, p in enumerate(two.points) if 0.09 < p[0] < 0.41 or 0.74 < p[0] < 1.86])
assert ops.mesh.decimate(density=str(density(20, 2.0) / 2)) == {'FINISHED'}
assert xs(two) == once, (once, xs(two))

# A straight one beside a wavy one: the wavy one keeps no more for the straight one's costing nothing to thin.
uneven = line([(x * 0.05, 0.0 if x < 12 else 0.05 * math.sin((x - 12) * 1.1)) for x in range(41)])
uneven.select_points(list(range(2, 9)) + list(range(15, 38)))
assert ops.mesh.decimate(density=str(density(20, 2.0) / 2)) == {'FINISHED'}
assert sum(1 for x in xs(uneven) if 0.09 < x < 0.41) == 1, ("8 segments to 2", xs(uneven))
# Just over what was asked, by less than a point: left as it is.
near = line([(x * 0.25, 0.0) for x in range(9)])
near.select_points(list(range(9)))
assert ops.mesh.decimate(density=str(density(7.45, 2.0))) == {'FINISHED'}
assert len(near.points) == 9, len(near.points)

# On the canvas: a layer half the size keeps half as many.
small = wave(81)
small.scale_x = small.scale_y = 0.5
small.select_points(list(range(81)))
assert ops.mesh.decimate(density="1") == {'FINISHED'}
print("half the size:", len(small.points))
assert abs((len(small.points) - 1) - (counts[0] - 1) / 2) <= 1, (len(small.points), counts)

# A closed line has as many segments as points.
circle = [(math.cos(a / 40 * math.tau), math.sin(a / 40 * math.tau)) for a in range(40)]
ring = line(circle, closed=True)
ring.select_points(list(range(40)))
assert ops.mesh.decimate(density=str(density(8, math.tau))) == {'FINISHED'}
assert len(ring.points) == 8, len(ring.points)
# All but one point selected: as long a stretch, that point staying.
ring = line(circle, closed=True)
ring.select_points([i for i in range(40) if i != 7])
assert ops.mesh.decimate(density=str(density(8, math.tau))) == {'FINISHED'}
assert len(ring.points) == 8, len(ring.points)
assert any(math.dist(p[:2], circle[7]) < 1e-5 for p in ring.points), "the unselected one"

# --- A handle alone selected counts as its point ----------------------------------------------------------------------
handle = line([(x * 0.25, 0.0) for x in range(9)])
handle.select_handle(0, 4, "OUT")
assert not any(p[2] for p in handle.points)
assert ops.mesh.decimate(density="0") == {'FINISHED'}
assert xs(handle) == [round(x * 0.25, 4) for x in range(9) if x != 4], xs(handle)

# --- The ones the line changes least without go first ----------------------------------------------------------------
bump = line([(x * 0.25, 0.5 * math.exp(-((x * 0.25 - 2.0) / 0.3) ** 2)) for x in range(17)])
bump.select_points(list(range(17)))
assert ops.mesh.decimate(density=str(density(7, 4.0))) == {'FINISHED'}
left = sorted((round(p[0], 4), round(p[1], 4)) for p in bump.points)
assert 8 <= len(left) <= 9, ("a longer line than its 4 across: 7 or 8 segments", left)
# The flat runs give up their points; the bump's top and its flanks stay.
for x in (1.75, 2.0, 2.25):
    assert any(abs(px - x) < 1e-3 for px, _ in left), ("the bump lost a point it needs", x, left)
flat = [px for px, _ in left if px < 1.0 or px > 3.0]
assert len(flat) <= 4, ("the flat runs keep points they don't need", left)

# An arc thins evenly: no stretch between kept points much longer than the rest.
arc = line([(math.cos(a / 32 * math.pi) * 2.0, math.sin(a / 32 * math.pi) * 2.0) for a in range(33)])
arc.select_points(list(range(33)))
assert ops.mesh.decimate(density=str(density(7, 2.0 * math.pi))) == {'FINISHED'}
angles = sorted(math.atan2(p[1], p[0]) for p in arc.points)
gaps = [b - a for a, b in zip(angles, angles[1:])]
print("arc of 33 at 7 segments: %d points, gaps %s" % (len(angles), ["%.2f" % g for g in gaps]))
assert len(angles) == 8, len(angles)
# (each end's handle points at its neighbour, as add_curve makes an open curve's ends, so the line really turns there
# and the point next to an end is the last to go: evenly between them)
inner = gaps[1:-1]
assert max(inner) < 1.5 * min(inner), ("the arc didn't thin evenly", gaps)

# --- Adjust Last Operation: the Density runs it again, live -------------------------------------------------------------
again = line([(math.cos(a / 32 * math.pi) * 2.0, math.sin(a / 32 * math.pi) * 2.0) for a in range(33)])
# (selected by an operator, as a click is: an undo step, so the panel's runs find it again)
assert ops.mesh.select_all() == {'FINISHED'}
assert ops.mesh.decimate() == {'FINISHED'}
assert abs(float(wm.last_operation()[1]["density"]) - density(7, 2.0 * math.pi)) < 1e-4, ("the last used", wm.last_operation())
ARC = 2.0 * math.pi
assert wm.redo_last(density=density(4, ARC)) == "FINISHED"
low = len(again.points)
assert wm.last_operation_note() == "%d of 33 points removed" % (33 - low), wm.last_operation_note()
assert wm.redo_last(density=density(29, ARC)) == "FINISHED"
high = len(again.points)
print("arc of 33: %d points at 4 segments, %d at 29" % (low, high))
assert low < high, ("a higher Density puts back points a lower one took out", low, high)
assert low == 5 and high == 30, (low, high)
# One undo step, whatever was tried.
ops.ed.undo()
assert len(again.points) == 33, len(again.points)
# Through a Density that takes nothing out, so has no step of its own, and back: the step before stays as it was.
ops.mesh.select_all()
assert ops.mesh.translate(move_x="0.5", move_y="0") == {'FINISHED'}
moved = sorted(p[0] for p in again.points)
steps = wm.undo_history()
assert ops.mesh.decimate(density=str(density(8, ARC))) == {'FINISHED'}
for segments, left in ((100, 33), (120, 33), (8, 9), (100, 33), (16, 17)):
    assert wm.redo_last(density=density(segments, ARC)) == "FINISHED", (segments, left)
    assert len(again.points) == left, (segments, left, len(again.points))
    assert abs(min(p[0] for p in again.points) - moved[0]) < 1e-5, ("the Move was undone", segments)
    assert wm.last_operation() is not None
ops.ed.undo()
assert sorted(p[0] for p in again.points) == moved, "one undo takes Decimate alone back"
assert wm.undo_history()[0][:len(steps[0])][-1] == steps[0][-1]
# Begun with nothing to take out, too; and refused then, nothing changes.
assert ops.mesh.decimate(density="1000") == {'FINISHED'}
assert wm.redo_last(density=-1) == "CANCELLED"
assert sorted(p[0] for p in again.points) == moved
assert wm.redo_last(density=density(8, ARC)) == "FINISHED" and len(again.points) == 9
ops.ed.undo()
assert sorted(p[0] for p in again.points) == moved
# Dyntopo's Resolution is untouched.
assert wm.sculpt_settings()["resolution"] == 50.0, wm.sculpt_settings()

# --- Nothing selected, or a drawing with animation: nothing to do -----------------------------------------------------
ops.mesh.select_none()
assert ops.mesh.decimate() == {'CANCELLED'}
keyed = line([(x * 0.25, 0.0) for x in range(9)])
keyed.keyframe_insert("points[0].pos", 10)
keyed.select_points(list(range(9)))
assert ops.mesh.decimate() == {'CANCELLED'}
assert len(keyed.points) == 9

# --- The popover's Simplify says how many went, too --------------------------------------------------------------------
whole = line([(x * 0.25, 0.0) for x in range(9)])
assert ops.sculpt.simplify(resolution="50") == {'FINISHED'}
assert wm.last_operation_note() == "%d points removed" % (9 - len(whole.points)), wm.last_operation_note()
assert len(whole.points) < 9

# --- Bone weights are part of the line's shape, not a reason to keep a point -------------------------------------------
assert ops.layer.new_bone() == {'FINISHED'}
rig = layers.active
ops.armature.bone_add(name="upper", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
ops.armature.bone_add(name="lower", head_x="1", head_y="0", tail_x="2", tail_y="0", parent="upper")


def limb(weights, count=41):
    """A straight line of that many points over the two bones, point i moved by {bone: share} weights(x)."""
    l = line([(x * 2.0 / (count - 1), 0.0) for x in range(count)])
    assert ops.layer.move_to_group(group=str(rig.id)) == {'FINISHED'}
    l = next(o for o in layers.all() if o.id == l.id)
    layers.active = l
    for i in range(count):
        for bone, share in weights(i * 2.0 / (count - 1)).items():
            ops.mesh.select_none()
            l.select_points([i])
            rig.select_bone(bone)
            layers.active = l
            assert ops.weight.assign(weight=str(share)) == {'FINISHED'}
    ops.mesh.select_none()
    l.select_points(list(range(count)))
    return l


# All alike, or none moved by a bone: as a line outside the rig.
for name, same in (("one bone", lambda x: {"upper": 1.0}), ("no bone", lambda x: {"upper": 0.0})):
    l = limb(same)
    assert all(l.weights), (name, l.weights[:3])
    assert ops.mesh.decimate(density="0") == {'FINISHED'}
    assert len(l.points) == 2, (name, len(l.points))
    l = limb(same, 9)
    ops.sculpt.simplify(resolution="50")
    assert len(l.points) == 2, ("Simplify", name, len(l.points))


def elbow(x):
    """The upper bone's to 0.8, the lower one's from 1.2, evenly over between."""
    lower = min(max((x - 0.8) / 0.4, 0.0), 1.0)
    return {"upper": 1.0} if lower == 0.0 else {"lower": 1.0} if lower == 1.0 else {"upper": 1.0 - lower, "lower": lower}


# Across an elbow the points where the bend begins and ends are the last to go.
l = limb(elbow)
assert abs(l.weights[20]["upper"] - 0.5) < 0.01, l.weights[20]
assert ops.mesh.decimate(density=str(density(3, 2.0))) == {'FINISHED'}
print("across the elbow:", xs(l))
assert xs(l) == [0.0, 0.8, 1.2, 2.0], xs(l)
l = limb(elbow)
ops.sculpt.simplify(resolution="50")
assert {0.0, 0.8, 1.2, 2.0} <= set(xs(l)) and len(l.points) < 10, ("Simplify", xs(l))

# --- Where no point may go it says why --------------------------------------------------------------------------------
zigzag = line([(x * 0.1, 0.05 * (x % 2)) for x in range(9)])
zigzag.select_points(list(range(9)))
ops.mesh.peak()
assert ops.mesh.decimate(density="0") == {'FINISHED'}
assert len(zigzag.points) == 9 and wm.last_operation_note() == "None can go: corners", wm.last_operation_note()

# Points that never go, crowded at one end, don't use up what the rest of the line should keep.
def crowded():
    corners = [(-0.01 * x, 0.004 * (x % 2)) for x in range(20, 0, -1)]
    arc = [(math.sin(a / 40 * math.pi), 1.0 - math.cos(a / 40 * math.pi)) for a in range(41)]
    l = line(corners + arc)
    l.select_points(list(range(20)))
    ops.mesh.peak()
    ops.mesh.select_none()
    l.select_points(list(range(61)))
    return l


l = crowded()
assert ops.mesh.decimate(density=str(density(6, math.pi))) == {'FINISHED'}
kept = [p for p in l.points if p[1] > 0.01]
print("beside crowded corners: %d of 40 on the arc" % len(kept))
# (One or two of its 6 segments go to the turn where it leaves the corners.)
assert 4 <= len(kept) <= 7, len(kept)
left = sorted(p[:2] for p in l.points)
l.select_points(list(range(len(l.points))))
assert ops.mesh.decimate(density=str(density(6, math.pi))) == {'FINISHED'}
assert sorted(p[:2] for p in l.points) == left, "a second run took more out"
assert wm.last_operation_note() == "Already this sparse", wm.last_operation_note()

print("Decimate Curve: ok")
