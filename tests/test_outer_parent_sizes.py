"""Bones of a nested bone group hung from a bone of a bone group around it (outer parents), from the 2026-12-17 sweep:
hanging and letting go keep the bones below where they rest, letting go by itself keeps the length, a stretched outer
bone carries them as a parent in their own group does, a pasted copy lets go where it rests, Symmetrize keeps their
length, Apply Pose as Rest on the outer group bends the drawings bound to them, and an IK End pinned to the scene works
its keyed poses out with the outer bone as it was on their frames.

Run with:  OpenAnimate --background --python tests/test_outer_parent_sizes.py
"""

import math

import oanim

ops, L = oanim.ops, oanim.data.layers


def find(l):
    return next(x for x in L.all() if x.id == l.id)


def byname(n):
    return next(x for x in L.all() if x.name == n)


def go(f):
    oanim.data.document.frame_current = f + 1
    oanim.data.document.frame_current = f


# --- A bone hung across keeps the bones below it where they were (a scaled inner group) ----------------------------
ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document; doc.frame_current = 0
ops.layer.new_bone(); outer = L.active; outer.name = "Outer"
ops.armature.bone_add(name="hip", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
ops.layer.new_bone(); inner = L.active; inner.name = "Inner"
assert ops.layer.move_to_group(group=str(outer.id)) == {'FINISHED'}
inner = find(inner); L.active = inner
ops.armature.bone_add(name="thigh", head_x="2", head_y="0", tail_x="2", tail_y="-1", parent="")
ops.armature.select_none()
ops.armature.bone_add(name="shin", head_x="2", head_y="-1", tail_x="2", tail_y="-2", parent="thigh")
find(inner).scale_x = 2.0; find(inner).scale_y = 2.0
doc.frame_current = 1; doc.frame_current = 0
before = find(inner).bone_pose("shin")
L.active = find(inner)
assert ops.armature.bone_parent_set(bone="thigh", parent="hip", parent_layer=str(outer.id)) == {'FINISHED'}
doc.frame_current = 1; doc.frame_current = 0
after = find(inner).bone_pose("shin")
thigh = find(inner).bone_pose("thigh")
assert all(abs(a - b) < 1e-4 for a, b in zip(before, after)), \
    f"shin moved when its parent was hung across: before {before}, after {after} (thigh now {thigh})"

# --- Letting go by itself (outer bone deleted, group moved out) keeps its length -----------------------------------
ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document; doc.frame_current = 0
ops.layer.new_bone(); outer = L.active; outer.name = "Outer"
ops.armature.bone_add(name="hip", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
ops.layer.new_bone(); inner = L.active; inner.name = "Inner"
assert ops.layer.move_to_group(group=str(outer.id)) == {'FINISHED'}
inner = find(inner); L.active = inner
ops.armature.bone_add(name="thigh", head_x="2", head_y="0", tail_x="2", tail_y="-1", parent="")
find(inner).scale_x = 2.0; find(inner).scale_y = 2.0
go(0)
rest = find(inner).bone_pose("thigh")
L.active = find(inner)
assert ops.armature.bone_parent_set(bone="thigh", parent="hip", parent_layer=str(outer.id)) == {'FINISHED'}
go(0)
problems = []
L.active = find(outer); ops.armature.select_none(); find(outer).select_bone("hip")
assert ops.armature.bone_delete() == {'FINISHED'}
go(0)
got = find(inner).bone_pose("thigh")
if not all(abs(a - b) < 1e-4 for a, b in zip(rest, got)):
    problems.append(f"outer bone deleted: thigh {got}, expected {rest}")
ops.ed.undo(); go(0)
L.active = find(inner)
assert ops.layer.move_to_group(group="0") == {'FINISHED'}
go(0)
got = find(inner).bone_pose("thigh")
if not all(abs(a - b) < 1e-4 for a, b in zip(rest, got)):
    problems.append(f"inner group moved out: thigh {got}, expected {rest}")
assert not problems, "; ".join(problems)

# --- A stretched outer bone carries a hung bone as one in its own group (Keep End Distance, its own width) ---------
def thigh_at_10(nested):
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document; doc.frame_current = 0; doc.auto_key = True
    ops.layer.new_bone(); outer = L.active; outer.name = "Outer"
    ops.armature.bone_add(name="hip", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
    if nested:
        ops.layer.new_bone(); inner = L.active; inner.name = "Inner"
        assert ops.layer.move_to_group(group=str(outer.id)) == {'FINISHED'}
        inner = find(inner); L.active = inner
        ops.armature.bone_add(name="thigh", head_x="2", head_y="0", tail_x="2.3", tail_y="-1", parent="")
        assert ops.armature.bone_parent_set(bone="thigh", parent="hip", parent_layer=str(outer.id)) == {'FINISHED'}
    else:
        inner = outer
        ops.armature.select_none()
        ops.armature.bone_add(name="thigh", head_x="2", head_y="0", tail_x="2.3", tail_y="-1", parent="hip")
    go(0)
    doc.frame_current = 10
    find(outer).bone_set("hip", scale=(1.0, 1.5))
    go(10)
    return find(inner).bone_pose("thigh")
same = thigh_at_10(False)
across = thigh_at_10(True)
assert all(abs(a - b) < 1e-3 for a, b in zip(same, across)), \
    f"hip stretched 1.5: thigh in the hip's own group {same}, hung from it across groups {across}"

# --- Pasted outside the outer group, a hung bone lets go where it rests --------------------------------------------
ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document; doc.frame_current = 0
ops.layer.new_bone(); outer = L.active; outer.name = "Outer"
ops.armature.bone_add(name="hip", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
ops.layer.new_bone(); inner = L.active; inner.name = "Inner"
assert ops.layer.move_to_group(group=str(outer.id)) == {'FINISHED'}
inner = find(inner); L.active = inner
ops.armature.bone_add(name="thigh", head_x="2", head_y="0", tail_x="2", tail_y="-1", parent="")
find(outer).bone_set("hip", angle=0.5)   # frame 0: the hip's rest turned, so its frame isn't the bone layer's
go(0)
L.active = find(inner)
assert ops.armature.bone_parent_set(bone="thigh", parent="hip", parent_layer=str(outer.id)) == {'FINISHED'}
go(0)
orig = find(inner).bone_pose("thigh")
ids = {l.id for l in L.all()}
L.active = find(inner)
assert ops.layer.copy() == {'FINISHED'}
L.active = find(outer)
ops.layer.select_none() if hasattr(ops.layer, "select_none") else None
# paste beside Outer, at the top level
ops.layer.new(); top = L.active
assert ops.layer.paste() == {'FINISHED'}
go(0)
pasted = next(l for l in L.all() if l.id not in ids and l.type == "BONE")
b = next(x for x in pasted.bones if x["name"] == "thigh")
got = pasted.bone_pose("thigh")
print("pasted parent:", pasted.parent, "outer_parent:", b["outer_parent"])
assert pasted.parent is None or pasted.parent.type != "BONE"
assert all(abs(x - y) < 1e-4 for x, y in zip(orig, got)), \
    f"pasted thigh rests at {got} in its bone layer, the original at {orig}"

# --- Symmetrize of a scaled bone group with a hung bone keeps its length -------------------------------------------
ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document; doc.frame_current = 0
ops.layer.new_bone(); body = L.active; body.name = "Body"
ops.armature.bone_add(name="clavicle_L", head_x="0.2", head_y="1", tail_x="0.8", tail_y="1", parent="")
ops.armature.select_none()
ops.armature.bone_add(name="clavicle_R", head_x="-0.2", head_y="1", tail_x="-0.8", tail_y="1", parent="")
ops.layer.new_bone(); arm = L.active; arm.name = "Arm_L"
assert ops.layer.move_to_group(group=str(body.id)) == {'FINISHED'}
arm = find(arm); L.active = arm
ops.armature.bone_add(name="upper_L", head_x="0.8", head_y="1", tail_x="1.5", tail_y="0.5", parent="")
find(arm).scale_x = 2.0; find(arm).scale_y = 2.0
go(0)
L.active = find(arm)
assert ops.armature.bone_parent_set(bone="upper_L", parent="clavicle_L", parent_layer=str(body.id)) == {'FINISHED'}
go(0)
for l in L.all():
    l.selected = False
L.active = find(arm)
assert ops.layer.symmetrize(direction="POSITIVE_TO_NEGATIVE") == {'FINISHED'}
go(0)
def doc_bone(layer, name):
    p = layer.bone_pose(name)
    return tuple(layer.to_document(p[:2])) + tuple(layer.to_document(p[2:]))
left, right = doc_bone(byname("Arm_L"), "upper_L"), doc_bone(byname("Arm_R"), "upper_R")
ll, lr = math.dist(left[:2], left[2:]), math.dist(right[:2], right[2:])
assert abs(ll - lr) < 1e-3 and abs(left[2] + right[2]) < 1e-3 and abs(left[3] - right[3]) < 1e-3, \
    f"upper_R {right} (length {lr:.4f}) doesn't mirror upper_L {left} (length {ll:.4f})"

# --- Apply Pose as Rest on the outer group bends the inner group's drawings with the hung bones --------------------
ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document; doc.frame_current = 0; doc.auto_key = True
ops.layer.new_bone(); outer = L.active; outer.name = "Outer"
# A still bone first, so the outer group's bones and the inner group's don't change alike bone for bone.
ops.armature.bone_add(name="root", head_x="0", head_y="2", tail_x="1", tail_y="2", parent="")
ops.armature.select_none()
ops.armature.bone_add(name="hip", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
ops.layer.new_bone(); inner = L.active; inner.name = "Inner"
assert ops.layer.move_to_group(group=str(outer.id)) == {'FINISHED'}
inner = find(inner); L.active = inner
ops.armature.bone_add(name="thigh", head_x="2", head_y="0", tail_x="2", tail_y="-1", parent="")
ops.layer.new(); art = L.active; art.add_curve([(2.0, -0.5), (2.0, -1.0)])
assert ops.layer.move_to_group(group=str(inner.id)) == {'FINISHED'}
L.active = find(art); assert ops.weight.automatic() == {'FINISHED'}
L.active = find(inner)
assert ops.armature.bone_parent_set(bone="thigh", parent="hip", parent_layer=str(outer.id)) == {'FINISHED'}
go(0)
doc.frame_current = 10
find(outer).bone_set("hip", angle=0.6)
go(10)
before_pts = find(art).shown()[0]
before_thigh = find(inner).to_document(find(inner).bone_pose("thigh")[:2])
L.active = find(outer)
assert ops.armature.apply_pose_as_rest() == {'FINISHED'}
go(10)
after_pts = find(art).shown()[0]
after_thigh = find(inner).to_document(find(inner).bone_pose("thigh")[:2])
assert all(abs(a - b) < 1e-3 for a, b in zip(before_thigh, after_thigh)), (before_thigh, after_thigh)
assert all(abs(a[0] - b[0]) < 1e-3 and abs(a[1] - b[1]) < 1e-3 for a, b in zip(before_pts, after_pts)), \
    f"frame 10 changed by Apply Pose as Rest: Art's points were {before_pts}, now {after_pts} (thigh head stayed at {after_thigh})"

# --- An IK End pinned to the scene works its keys out with the outer bone as it was on their frames ----------------
def tip_aim(nested):
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document; doc.frame_current = 0; doc.auto_key = True; doc.auto_freeze_keys = False
    ops.layer.new_bone(); outer = L.active; outer.name = "Outer"
    ops.armature.bone_add(name="hip", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
    if nested:
        ops.layer.new_bone(); inner = L.active; inner.name = "Inner"
        assert ops.layer.move_to_group(group=str(outer.id)) == {'FINISHED'}
        inner = find(inner); L.active = inner
        ops.armature.bone_add(name="thigh", head_x="2", head_y="0", tail_x="2.3", tail_y="-1", parent="")
    else:
        inner = outer
        ops.armature.select_none()
        ops.armature.bone_add(name="thigh", head_x="2", head_y="0", tail_x="2.3", tail_y="-1", parent="hip")
    ops.armature.select_none()
    ops.armature.bone_add(name="shin", head_x="2.3", head_y="-1", tail_x="2", tail_y="-2", parent="thigh")
    if nested:
        assert ops.armature.bone_parent_set(bone="thigh", parent="hip", parent_layer=str(outer.id)) == {'FINISHED'}
    L.active = find(inner)
    assert ops.armature.ik_end_add(bone="shin") == {'FINISHED'}
    assert ops.armature.ik_base_add(bone="thigh") == {'FINISHED'}
    go(0)
    rest_tip = find(inner).bone_pose("shin")[2:]
    doc.frame_current = 10
    L.active = find(inner); find(inner).select_bone("shin")
    assert ops.armature.ik_pin_set(bone="shin", to="SCENE") == {'FINISHED'}
    for f in (10, 20):
        go(f)
        find(outer).keyframe_insert('bones["hip"].angle', f)
        find(inner).keyframe_insert('bones["shin"].angle', f)
        find(inner).keyframe_insert('bones["thigh"].angle', f)
    print("pin keys frames", [k["frame"] for k in find(inner).keyframes('bones["shin"].angle')])
    doc.frame_current = 15
    find(outer).bone_set("hip", angle=0.8)
    go(15)
    p = find(inner).bone_pose("shin")
    aim = math.atan2(p[3] - p[1], p[2] - p[0])
    want = math.atan2(rest_tip[1] - p[1], rest_tip[0] - p[0])
    return aim, want, p, rest_tip
a0, w0, _, _ = tip_aim(False)
assert abs(math.remainder(a0 - w0, 2 * math.pi)) < 1e-2, ("control (one bone group) should hold", a0, w0)
a1, w1, p, rest_tip = tip_aim(True)
assert abs(math.remainder(a1 - w1, 2 * math.pi)) < 1e-2, \
    (f"nested: on frame 15 the shin aims at {math.degrees(a1):.2f} deg, the pinned point (its rest tip {rest_tip}) "
     f"is at {math.degrees(w1):.2f} deg from its head {p[:2]}; with one bone group it aims at it "
     f"({math.degrees(a0):.2f} vs {math.degrees(w0):.2f})")

# --- IK keyed poses in an inner group's action take the outer bone as held there ------------------------------------------
def ik_keyed_held():
    import math, oanim
    ops, L = oanim.ops, oanim.data.layers
    def D(): return oanim.data.document
    def find(l): return next(x for x in L.all() if x.id == l.id)
    def byname(n): return next(x for x in L.all() if x.name == n)
    def go(f):
        D().frame_current = f + 1; D().frame_current = f
    def fresh():
        ops.wm.read_homefile(confirmed="1")
        d = D(); d.frame_current = 0; d.auto_key = True; d.auto_freeze_keys = False
    def bone_group(name, parent=None):
        ops.layer.new_bone(); g = L.active; g.name = name
        if parent is not None:
            assert ops.layer.move_to_group(group=str(parent.id)) == {'FINISHED'}
        return find(g)
    def add_bone(rig, name, head, tail, parent=""):
        L.active = find(rig); ops.armature.select_none()
        assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]), parent=parent) == {'FINISHED'}
    def angle(rig, n): return next(b for b in find(rig).bones if b["name"] == n)["angle"]
    def docpose(layer, n):
        p = find(layer).bone_pose(n)
        return tuple(find(layer).to_document(p[:2])) + tuple(find(layer).to_document(p[2:]))
    def aim(p): return math.atan2(p[3]-p[1], p[2]-p[0])
    def close(a, b, eps=1e-3):
        if isinstance(a, (tuple, list)): return len(a) == len(b) and all(close(x, y, eps) for x, y in zip(a, b))
        return abs(a - b) < eps
    # Outer (hip) animated on the mainline; Inner's IK chain (thigh, shin) hung from hip, shin pinned to SCENE.
    # In Inner's action the hip holds its setup on every frame, so the chain's keyed poses (keys at 10 and 20, all the same
    # pose) should give the same shin on 10, 15 and 20.
    fresh(); d = D()
    outer = bone_group("Outer"); add_bone(outer, "hip", (0, 0), (1, 0))
    inner = bone_group("Inner", outer)
    add_bone(inner, "thigh", (2, 0), (2.3, -1)); add_bone(inner, "shin", (2.3, -1), (2, -2), parent="thigh")
    L.active = find(inner)
    assert ops.armature.bone_parent_set(bone="thigh", parent="hip", parent_layer=str(outer.id)) == {'FINISHED'}
    assert ops.armature.ik_end_add(bone="shin") == {'FINISHED'}
    assert ops.armature.ik_base_add(bone="thigh") == {'FINISHED'}
    go(0)
    # mainline: hip turns
    for f, a in ((10, 0.8), (20, 0.0)):
        d.frame_current = f; find(outer).bone_set("hip", angle=a); go(f)
    go(10); print("mainline hip at 10", angle(outer, "hip"))
    L.active = find(inner)
    assert ops.anim.action_new(name="Kick", layer=str(inner.id)) == {'FINISHED'}, d.action
    go(10)
    assert close(angle(outer, "hip"), 0.0), ("hip holds setup in Kick", angle(outer, "hip"))
    find(inner).select_bone("shin")
    assert ops.armature.ik_pin_set(bone="shin", to="SCENE") == {'FINISHED'}
    for f in (10, 20):
        go(f)
        find(inner).keyframe_insert('bones["shin"].angle', f)
        find(inner).keyframe_insert('bones["thigh"].angle', f)
    res = {}
    for f in (10, 15, 20):
        go(f); res[f] = docpose(inner, "shin")
    print(res)
    assert close(res[10], res[20]) , res
    assert close(res[15], res[10]), ("in Kick, hip held at setup and chain keys equal on 10 and 20: shin on 15 should be as on 10",
                                     "f10", res[10], "f15", res[15])


ik_keyed_held()

# --- IK keyed poses across three nested bone groups take the outermost bone's keys ----------------------------------------
def ik_keyed_three():
    import math, oanim
    ops, L = oanim.ops, oanim.data.layers
    def D(): return oanim.data.document
    def find(l): return next(x for x in L.all() if x.id == l.id)
    def byname(n): return next(x for x in L.all() if x.name == n)
    def go(f):
        D().frame_current = f + 1; D().frame_current = f
    def fresh():
        ops.wm.read_homefile(confirmed="1")
        d = D(); d.frame_current = 0; d.auto_key = True; d.auto_freeze_keys = False
    def bone_group(name, parent=None):
        ops.layer.new_bone(); g = L.active; g.name = name
        if parent is not None:
            assert ops.layer.move_to_group(group=str(parent.id)) == {'FINISHED'}
        return find(g)
    def add_bone(rig, name, head, tail, parent=""):
        L.active = find(rig); ops.armature.select_none()
        assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]), parent=parent) == {'FINISHED'}
    def angle(rig, n): return next(b for b in find(rig).bones if b["name"] == n)["angle"]
    def docpose(layer, n):
        p = find(layer).bone_pose(n)
        return tuple(find(layer).to_document(p[:2])) + tuple(find(layer).to_document(p[2:]))
    def aim(p): return math.atan2(p[3]-p[1], p[2]-p[0])
    def close(a, b, eps=1e-3):
        if isinstance(a, (tuple, list)): return len(a) == len(b) and all(close(x, y, eps) for x, y in zip(a, b))
        return abs(a - b) < eps
    # An IK chain in group C hung from bone "knee" of group B, itself hung from "hip" of group A (3 nested bone groups).
    # The hip turns on the mainline. The chain's keyed poses should use the hip as its keys put it on their frames, as when
    # all bones are in one group (control).
    def run(nested):
        fresh(); d = D()
        A = bone_group("A"); add_bone(A, "hip", (0, 0), (1, 0))
        if nested:
            B = bone_group("B", A); add_bone(B, "knee", (1, 0), (2, 0))
            L.active = find(B)
            assert ops.armature.bone_parent_set(bone="knee", parent="hip", parent_layer=str(A.id)) == {'FINISHED'}
            C = bone_group("C", B)
            add_bone(C, "thigh", (2, 0), (2.3, -1)); add_bone(C, "shin", (2.3, -1), (2, -2), parent="thigh")
            L.active = find(C)
            assert ops.armature.bone_parent_set(bone="thigh", parent="knee", parent_layer=str(B.id)) == {'FINISHED'}
        else:
            B = C = A
            add_bone(A, "knee", (1, 0), (2, 0), parent="hip")
            add_bone(A, "thigh", (2, 0), (2.3, -1), parent="knee"); add_bone(A, "shin", (2.3, -1), (2, -2), parent="thigh")
        L.active = find(C)
        assert ops.armature.ik_end_add(bone="shin") == {'FINISHED'}
        assert ops.armature.ik_base_add(bone="thigh") == {'FINISHED'}
        go(0); rest_tip = docpose(C, "shin")[2:]
        d.frame_current = 10
        L.active = find(C); find(C).select_bone("shin")
        assert ops.armature.ik_pin_set(bone="shin", to="SCENE") == {'FINISHED'}
        for f in (10, 20):
            go(f)
            find(A).keyframe_insert('bones["hip"].angle', f)
            find(C).keyframe_insert('bones["shin"].angle', f)
            find(C).keyframe_insert('bones["thigh"].angle', f)
        d.frame_current = 15; find(A).bone_set("hip", angle=0.8); go(15)
        p = docpose(C, "shin")
        return p, rest_tip
    pc, tc = run(False)
    pn, tn = run(True)
    print("control", pc, tc, "nested", pn, tn)
    assert close(pc, pn), (f"frame 15, hip turned 0.8: shin (document) with one bone group {pc}, across 3 nested groups {pn}")


ik_keyed_three()

print("outer parent sizes: ok")
