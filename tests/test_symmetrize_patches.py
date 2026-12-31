"""Layer Symmetrize takes Joint Patches across: the other side's layers get one like it, its crease the mirror image, its Length
and Side keys and its patch shape mirrored with it; a layer in the middle is patched to both sides. Done again it changes that
one, and never adds a second.

Run with:  OpenAnimate --background --python tests/test_symmetrize_patches.py
"""

import math
import pathlib
import tempfile

import oanim

ops, mask = oanim.ops, oanim.ops.mask
DONE, REFUSED = {'FINISHED'}, {'CANCELLED'}


def fresh():
    assert ops.wm.read_homefile(confirmed="1") == DONE
    d = oanim.data.document
    d.auto_key = True
    d.frame_current = 0
    return d


def L():
    return oanim.data.layers


def find(name):
    return next((l for l in L().all() if l.name == name), None)


def pick(*names):
    for l in L().all():
        l.selected = l.name in names
    L().active = find(names[-1])


def shape(name, points):
    ops.layer.new()
    l = L().active
    l.name = name
    l.add_curve(points, closed=True, fill=True)
    return l


def bar(name, a, b, half=0.1):
    """A bar from a to b with points along it."""
    d = math.dist(a, b)
    u = ((b[0] - a[0]) / d, (b[1] - a[1]) / d)
    at = lambda t, s: (a[0] + u[0] * d * t - u[1] * half * s, a[1] + u[1] * d * t + u[0] * half * s)
    return shape(name, [at(k / 4, -1) for k in range(5)] + [at(k / 4, 1) for k in reversed(range(5))])


def patch(*names):
    """The one patch between two layers."""
    found = [p for p in oanim.data.joint_patches if set(p["layers"]) == set(names)]
    assert len(found) <= 1, found
    return found[0] if found else None


def count():
    return len(oanim.data.joint_patches)


def mirror_gap(p, q, axis=0.0):
    """How far patch q's creases are from patch p's flipped across x = axis."""
    a = [(2 * axis - x, y) for c in p["creases"] for x, y in c]
    b = [tuple(v) for c in q["creases"] for v in c]
    assert a and b, (p, q)
    near = lambda v, w: min(math.dist(v, x) for x in w)
    return max(max(near(v, b) for v in a), max(near(v, a) for v in b))


def same_settings(p, q):
    return all(p[k] == q[k] for k in ("crease", "ends", "enabled", "render")) and abs(p["length"] - q["length"]) < 1e-6


# --- An arm lying across: its patch is made for the other arm, the longer corner the mirror image's ----------------------
# (Corners beside each other: the left one's mirror image is the right one. An upright pair's, the lower one's, is the lower.)
for name, a, m, b, turned in (("upright line of joints", (0.6, 0.8), (0.6, 0.3), (0.6, -0.3), True),
                              ("lying", (0.2, 0.0), (0.7, 0.0), (1.2, 0.0), False)):
    d = fresh()
    over = 0.12
    u = ((b[0] - a[0]) / math.dist(a, b), (b[1] - a[1]) / math.dist(a, b))
    bar("Upper_L", a, (m[0] + u[0] * over, m[1] + u[1] * over))
    bar("Lower_L", (m[0] - u[0] * over, m[1] - u[1] * over), b, 0.08)
    assert mask.joint_add(layers="Upper_L|Lower_L", crease="ALWAYS", length="0.6", side="0.2", ends="FLAT") == DONE
    pick("Upper_L", "Lower_L")
    assert ops.layer.symmetrize() == DONE
    made = patch("Upper_R", "Lower_R")
    was = patch("Upper_L", "Lower_L")
    assert made and count() == 2, (name, oanim.data.joint_patches)
    assert same_settings(was, made) and made["front"] == "Lower_R", (name, was, made)
    assert abs(made["side"] - (0.8 if turned else 0.2)) < 1e-6, (name, made["side"])
    assert mirror_gap(was, made) < 2e-3, (name, mirror_gap(was, made))
    # Again: the same patch, changed as the source's is.
    assert mask.joint_set(patch=str(was["id"]), length="0.3", side="0.9", crease="ALWAYS", ends="BRUSH", render="0") == DONE
    pick("Upper_L", "Lower_L")
    assert ops.layer.symmetrize() == DONE
    again = patch("Upper_R", "Lower_R")
    assert count() == 2 and again["id"] == made["id"], (name, oanim.data.joint_patches)
    assert same_settings(patch("Upper_L", "Lower_L"), again) and abs(again["side"] - (0.1 if turned else 0.9)) < 1e-6, again
    # One undo step.
    ops.ed.undo()
    assert abs(patch("Upper_R", "Lower_R")["length"] - 0.6) < 1e-6
    ops.ed.undo()
    ops.ed.undo()
    assert count() == 1, oanim.data.joint_patches

# --- One of the two alone, its other's other side there already ------------------------------------------------------------
d = fresh()
bar("Upper_L", (0.6, 0.8), (0.6, 0.18))
bar("Lower_L", (0.6, 0.42), (0.6, -0.3), 0.08)
pick("Upper_L", "Lower_L")
assert ops.layer.symmetrize() == DONE and count() == 0
assert mask.joint_add(layers="Upper_L|Lower_L", crease="ALWAYS", length="0.4") == DONE
pick("Lower_L")
assert ops.layer.symmetrize() == DONE
assert count() == 2 and patch("Upper_R", "Lower_R"), oanim.data.joint_patches
# With no other side to join, none.
d = fresh()
bar("Upper_L", (0.6, 0.8), (0.6, 0.18))
bar("Lower_L", (0.6, 0.42), (0.6, -0.3), 0.08)
assert mask.joint_add(layers="Upper_L|Lower_L", crease="ALWAYS", length="0.4") == DONE
pick("Lower_L")
assert ops.layer.symmetrize() == DONE
assert count() == 1, oanim.data.joint_patches

# --- A band in the middle is patched to both sides; the other side's own patches stay ----------------------------------------
d = fresh()
shape("Muff_L", [(0.4, -0.3), (0.8, -0.3), (0.8, 0.3), (0.4, 0.3)])
shape("Muff_R", [(-0.4, -0.3), (-0.8, -0.3), (-0.8, 0.3), (-0.4, 0.3)])
shape("Strap", [(-0.7, -0.6), (-0.5, -0.6), (-0.5, 0.0), (-0.7, 0.0)])
bar("Band", (-0.6, 0.1), (0.6, 0.1), 0.05)
assert mask.joint_add(layers="Band|Muff_L", crease="ALWAYS", length="0") == DONE
assert mask.joint_add(layers="Strap|Muff_R", crease="ALWAYS", length="0.5") == DONE
own = patch("Strap", "Muff_R")
pick("Muff_L")
assert ops.layer.symmetrize() == DONE
assert count() == 3 and patch("Band", "Muff_R")["length"] == 0.0, oanim.data.joint_patches
assert patch("Strap", "Muff_R") == own, "the other side's own"
assert not find("Band").line_shows(-0.6, 0.15) and not find("Band").line_shows(0.6, 0.15), "joined on both sides"

# --- Keys: Length as it is, Side turned over, in time with the source's -------------------------------------------------------


def keyed_arm():
    d = fresh()
    bar("Upper_L", (0.6, 0.8), (0.6, 0.18))
    bar("Lower_L", (0.6, 0.42), (0.6, -0.3), 0.08)
    assert mask.joint_add(layers="Upper_L|Lower_L", crease="ALWAYS", length="0.4", side="0.2") == DONE
    pid = patch("Upper_L", "Lower_L")["id"]
    first = find(patch("Upper_L", "Lower_L")["layers"][0])
    d.frame_current = 10
    assert ops.anim.keyframe_toggle(layer=str(first.id), paths=f"joint_patches[{pid}].side") == DONE
    assert ops.anim.keyframe_toggle(layer=str(first.id), paths=f"joint_patches[{pid}].length") == DONE
    assert mask.joint_set(patch=str(pid), side="0.9", length="0.8") == DONE
    d.frame_current = 0
    return d, pid


def shown(d, frame, *names):
    d.frame_current = frame
    p = patch(*names)
    return round(p["length"], 4), round(p["side"], 4)


d, pid = keyed_arm()
pick("Upper_L", "Lower_L")
assert ops.layer.symmetrize() == DONE
for frame in (0, 4, 10, 12):
    a, b = shown(d, frame, "Upper_L", "Lower_L"), shown(d, frame, "Upper_R", "Lower_R")
    assert a[0] == b[0] and abs(a[1] + b[1] - 1.0) < 2e-4, (frame, a, b)
assert shown(d, 10, "Upper_R", "Lower_R") == (0.8, 0.1), shown(d, 10, "Upper_R", "Lower_R")
with tempfile.TemporaryDirectory() as folder:
    path = str(pathlib.Path(folder) / "both.oanim")
    assert ops.wm.save_as_mainfile(filepath=path) == DONE
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == DONE
d = oanim.data.document
assert count() == 2 and shown(d, 10, "Upper_R", "Lower_R") == (0.8, 0.1), "saved"

# Keep Partner's keeps the keys the other side's patch has; None leaves it without any.
d.frame_current = 10
assert mask.joint_set(patch=str(patch("Upper_R", "Lower_R")["id"]), length="0.55") == DONE
d.frame_current = 0
pick("Upper_L", "Lower_L")
assert ops.layer.symmetrize(animation="KEEP_PARTNER") == DONE
assert shown(d, 10, "Upper_R", "Lower_R") == (0.55, 0.1), shown(d, 10, "Upper_R", "Lower_R")
d.frame_current = 0
pick("Upper_L", "Lower_L")
assert ops.layer.symmetrize(animation="NONE") == DONE
assert shown(d, 10, "Upper_R", "Lower_R") == shown(d, 0, "Upper_R", "Lower_R") == (0.4, 0.8), shown(d, 10, "Upper_R", "Lower_R")
assert shown(d, 10, "Upper_L", "Lower_L") == (0.8, 0.9), "the source's own keep theirs"

# --- A patch shape: mirrored with its patch, once, and its own layer the one changed after -----------------------------------
d = fresh()
bar("Upper_L", (0.6, 0.8), (0.6, 0.18))
bar("Lower_L", (0.6, 0.42), (0.6, -0.3), 0.08)
assert mask.joint_add(layers="Upper_L|Lower_L", crease="SHAPE") == DONE
zone = find("Lower_L Patch Shape")
zone.set_point(0, (0.45, 0.5))
layers_before = len(L().all())
pick("Upper_L", "Lower_L")
assert ops.layer.symmetrize() == DONE
made = patch("Upper_R", "Lower_R")
assert made and made["crease"] == "SHAPE" and made["shape"] == "Lower_R Patch Shape", oanim.data.joint_patches
assert len(L().all()) == layers_before + 3, [l.name for l in L().all()]


def across(a, b):
    """How far layer b's points are from layer a's flipped."""
    p = [a.to_document(v[:2]) for v in a.points]
    q = [b.to_document(v[:2]) for v in b.points]
    assert len(p) == len(q) > 0, (len(p), len(q))
    return max(min(math.dist((-x, y), w) for w in q) for x, y in p)


assert across(zone, find("Lower_R Patch Shape")) < 1e-5
zone.set_point(1, (0.62, 0.55))
pick("Upper_L", "Lower_L")
assert ops.layer.symmetrize() == DONE
assert count() == 2 and len(L().all()) == layers_before + 3, [l.name for l in L().all()]
assert across(zone, find("Lower_R Patch Shape")) < 1e-5, "changed with it"
# The shape alone picked: the other one's, never turned over in place.
where = [p[:2] for p in zone.points]
zone.set_point(1, (0.64, 0.57))
where[1] = zone.points[1][:2]
pick("Lower_L Patch Shape")
assert ops.layer.symmetrize() == DONE
assert [p[:2] for p in zone.points] == where, "the one picked stays"
assert across(zone, find("Lower_R Patch Shape")) < 1e-5
# Without a shape any more, the other side's goes too.
assert mask.joint_remove(patch=str(patch("Upper_L", "Lower_L")["id"])) == DONE
assert mask.joint_add(layers="Upper_L|Lower_L", crease="ALWAYS", length="0.5") == DONE
pick("Upper_L", "Lower_L")
assert ops.layer.symmetrize() == DONE
assert patch("Upper_R", "Lower_R")["crease"] == "ALWAYS" and find("Lower_R Patch Shape") is None, [l.name for l in L().all()]

# --- A whole arm in a bone group, its elbow bent: the two stay mirror images on every frame ------------------------------------
d = fresh()
ops.layer.new_bone()
rig = L().active
rig.name = "Arm_L"
ops.armature.bone_add(name="Upper", head_x="0.6", head_y="0.8", tail_x="0.6", tail_y="0.3", parent="")
ops.armature.bone_add(name="Lower", head_x="0.6", head_y="0.3", tail_x="0.6", tail_y="-0.3", parent="Upper")
rig = rig.id
for name, a, b, half in (("UpperArm_L", (0.6, 0.8), (0.6, 0.18), 0.1), ("LowerArm_L", (0.6, 0.42), (0.6, -0.3), 0.08)):
    l = bar(name, a, b, half)
    pick(name)
    assert ops.layer.move_to_group(group=str(rig)) == DONE
    assert ops.layer.parent_bone_set(bone="Upper" if name == "UpperArm_L" else "Lower") == DONE
assert mask.joint_add(layers="UpperArm_L|LowerArm_L", crease="SHAPE") == DONE
assert mask.joint_set(patch=str(patch("UpperArm_L", "LowerArm_L")["id"]), length="0.7") == DONE
total = len(L().all())
pick("Arm_L")
assert ops.layer.symmetrize() == DONE
made = patch("UpperArm_R", "LowerArm_R")
assert made and made["shape"] == "LowerArm_R Patch Shape", (oanim.data.joint_patches, [l.name for l in L().all()])
grown = len(L().all())
pick("Arm_L")
assert ops.layer.symmetrize() == DONE
assert count() == 2 and len(L().all()) == grown, [l.name for l in L().all()]
assert patch("UpperArm_R", "LowerArm_R")["shape"] == "LowerArm_R Patch Shape", oanim.data.joint_patches

print("symmetrize patches ok")
