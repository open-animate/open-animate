"""What goes by a layer's other side goes by the groups it is in, and by the numbers added to names taken, everywhere: a name
numbered twice is found again (Symmetrize, Keep Partner's, Mirror X), a mirrored action's keys go to the other side's own layer
(a Joint Patch's shape too), a copy's masks name the other side of what its original's name, the menu's tooltip says where a new
one goes when the group there can't hold it, Mirror X carries the order of numbered layers over, a bone's shape is its own
group's, and a new layer goes under what is clipped to it.

Run with:  OpenAnimate --background --python tests/test_symmetrize_other_sides.py
"""

import json
import math
import os
import tempfile
import zipfile

import _oanim
import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
FIN = {'FINISHED'}


def path(l):
    names = []
    while l:
        names.append(l.name)
        l = l.parent
    return "/".join(reversed(names))


def at(where):
    found = [l for l in layers.all() if path(l) == where]
    assert len(found) == 1, (where, sorted(path(l) for l in layers.all()))
    return found[0]


def by_id(layer_id):
    return next(l for l in layers.all() if l.id == layer_id)


def inside(where):
    return [c.name for c in at(where).children]


def fresh():
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0


def pick(*wheres):
    ids = [at(w).id if isinstance(w, str) else w for w in wheres]
    for l in layers.all():
        l.selected = l.id in ids
    layers.active = by_id(ids[-1])


def put(layer_id, where):
    pick(layer_id)
    now = layers.active.parent.id if layers.active.parent else 0
    want = at(where).id if where else 0
    if now != want:
        assert ops.layer.move_to_group(group=str(want)) == FIN, where
    return by_id(layer_id)


def group(where, bones=False):
    parent, _, name = where.rpartition("/")
    assert (ops.layer.new_bone() if bones else ops.layer.new_group()) == FIN
    l = put(layers.active.id, parent)
    l.name = name
    return l


def draw(where, x, y=0.0, size=0.2):
    """A triangle with its corner at x, y, pointing away from the middle."""
    parent, _, name = where.rpartition("/")
    assert ops.layer.new() == FIN
    l = put(layers.active.id, parent)
    l.name = name
    out = size if x > 0 else -size
    l.add_curve([(x, y), (x + out, y), (x, y + 2 * size)], closed=True, fill=True)
    return l


def symmetrize(*wheres, **kw):
    pick(*wheres)
    assert ops.layer.symmetrize(**kw) == FIN, wheres


def bone(rig, name, head, tail):
    layers.active = at(rig)
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]),
                                 tail_y=str(tail[1]), parent="") == FIN


# --- A name numbered twice is found again ------------------------------------------------------------------------------
def lashes():
    fresh()
    group("Eye_L")
    group("Other_R")
    draw("Eye_L/Lash_L", 1.0)
    draw("Eye_L/Lash_L 1", 1.0, 1.0)
    draw("Other_R/Lash_R 1", -1.0, 3.0)


lashes()
group("Eye_R")
draw("Eye_R/Lid_R", -1.0)
for _ in range(3):
    symmetrize("Eye_L/Lash_L 1")
assert len(inside("Eye_R")) == 2, inside("Eye_R")
assert "Lash_R 1 1" in inside("Eye_R"), "numbered once more: the name was taken"

lashes()
symmetrize("Eye_L")
twice = at("Eye_R/Lash_R 1 1").id
doc.frame_current = 10
layers.active = by_id(twice)
by_id(twice).opacity = 0.25
by_id(twice).keyframe_insert("opacity")
doc.frame_current = 0
symmetrize("Eye_L", animation="KEEP_PARTNER")
again = at("Eye_R/Lash_R 1 1")
doc.frame_current = 10
assert again.id == twice and abs(again.opacity - 0.25) < 1e-4, ("the partner's own keys", again.id, twice, again.opacity)
doc.frame_current = 0
pick("Eye_L/Lash_L 1")
assert ops.layer.mirror_x_set(on="1") == FIN
assert at("Eye_R/Lash_R 1 1").mirror_x and not at("Eye_R/Lash_R").mirror_x, "Mirror X goes with the same one"

# Of two numbered there, neither its very name, it is the one numbered once more than it, whichever comes first.
for names in (("Lash_R 2", "Lash_R 1 1"), ("Lash_R 1 1", "Lash_R 2")):
    fresh()
    group("Eye_L")
    draw("Eye_L/Lash_L 1", 1.0)
    group("Eye_R")
    for y, name in enumerate(names):
        draw("Eye_R/" + name, -1.0, y)
    pick("Eye_L/Lash_L 1")
    assert ops.layer.mirror_x_set(on="1") == FIN
    assert at("Eye_R/Lash_R 1 1").mirror_x and not at("Eye_R/Lash_R 2").mirror_x, names

# --- A mirrored action's keys go to the other side's own layer ------------------------------------------------------------


def action_mirrored(moves):
    """Turn_L's action with a point of each layer moved, mirrored onto Turn_R by Symmetrize on its bone."""
    layers.active = at("Body")
    at("Body").select_bone("Turn_L")
    assert ops.anim.action_new(name="Turn_L", action_bone="1") == FIN
    doc.frame_current = 10
    turn = next(b for b in at("Body").bones if b["name"] == "Turn_L")
    at("Body").bone_set("Turn_L", angle=turn["setup_angle"] + 0.5)
    for layer_id, (dx, dy) in moves:
        l = by_id(layer_id)
        layers.active = l
        x, y = l.points[1][:2]
        l.set_point(1, (x + dx, y + dy))
    doc.frame_current = 0
    doc.action = ""
    layers.active = at("Body")
    at("Body").select_bone("Turn_L")
    assert ops.armature.symmetrize() == FIN


def shown_in(layer_id, action):
    layers.active = at("Body")
    doc.action = action
    doc.frame_current = 10
    l = by_id(layer_id)
    places = [l.to_document(p[:2]) for p in l.shown()[0]]
    doc.frame_current = 0
    layers.active = at("Body")
    doc.action = ""
    return places


def check_mirrored(left, right):
    a, b, rest = shown_in(left, "Turn_L"), shown_in(right, "Turn_R"), shown_in(right, "")
    assert max(math.dist(p, q) for p, q in zip(b, rest)) > 0.05, ("moves in the mirrored action", by_id(right).name)
    off = max(min(math.dist((-x, y), q) for q in b) for x, y in a)
    assert off < 1e-3, ("the mirror image", by_id(right).name, off)


fresh()
group("Body", bones=True)
bone("Body", "Turn_L", (1.5, 1.5), (2.0, 1.5))
pairs = []
for name, y in (("Glove", 3.0), ("Boot", 0.0)):
    for side in ("_L", "_R"):
        group("Body/" + name + side)
    draw("Body/%s_L/Base_L" % name, 1.0, y)
    symmetrize("Body/%s_L/Base_L" % name)
    pairs.append((at("Body/%s_L/Base_L" % name).id, at("Body/%s_R" % name).children[0].id))
assert at("Body/Boot_R").children[0].name == "Base_R 1", "numbered: the glove has a Base_R"
action_mirrored([(pairs[0][0], (0.1, 0.2)), (pairs[1][0], (0.3, 0.0))])
for left, right in pairs:
    check_mirrored(left, right)


def bar(where, a, b, half):
    d = math.dist(a, b)
    ux, uy = (b[0] - a[0]) / d, (b[1] - a[1]) / d

    def place(t, s):
        return (a[0] + ux * d * t - uy * half * s, a[1] + uy * d * t + ux * half * s)

    parent, _, name = where.rpartition("/")
    assert ops.layer.new() == FIN
    l = put(layers.active.id, parent)
    l.name = name
    l.add_curve([place(k / 4, -1) for k in range(5)] + [place(k / 4, 1) for k in reversed(range(5))], closed=True, fill=True)


fresh()
group("Body", bones=True)
bone("Body", "Turn_L", (1.5, 1.5), (2.0, 1.5))
bar("Body/Upper_L", (0.6, 0.8), (0.6, 0.18), 0.1)
bar("Body/Lower_L", (0.6, 0.42), (0.6, -0.3), 0.08)
assert ops.mask.joint_add(layers="Upper_L|Lower_L", crease="SHAPE") == FIN
symmetrize("Body/Upper_L", "Body/Lower_L")
ids = {l.name: l.id for l in layers.all()}
action_mirrored([(ids["Lower_L Patch Shape"], (0.2, 0.1)), (ids["Lower_L"], (0.2, 0.1))])
check_mirrored(ids["Lower_L"], ids["Lower_R"])
check_mirrored(ids["Lower_L Patch Shape"], ids["Lower_R Patch Shape"])

# --- A copy's masks name the other side of what its original's name -----------------------------------------------------


def named(where):
    return sorted(n for card in at(where).masks for step in card["steps"] for n in step["layers"])


for sources, want in ((("Cuff_R",), ["Cuff_L"]), (("Cuff_L", "Cuff_R"), ["Cuff_L", "Cuff_R"])):
    for picks in (("Trim_L",), ("Cuff_L", "Trim_L"), ("Trim_L", "Cuff_L")):
        for clip in (False, True):
            fresh()
            draw("Cuff_L", 1.0)
            draw("Cuff_R", -1.0)
            draw("Trim_L", 1.0, 0.1)
            if clip:
                assert ops.mask.clip_to_layers(layer=str(at("Trim_L").id), sources="|".join(sources)) == FIN
            else:
                pick("Trim_L")
                assert ops.mask.add(sources="|".join(str(at(s).id) for s in sources)) == FIN
            symmetrize(*picks)
            assert named("Trim_R") == want, (sources, picks, clip, named("Trim_R"))

# In one group with it: what the copy's own mask named is still told from what the other side's now holds.
fresh()
for side, x in (("_L", 1.0), ("_R", -1.0)):
    group("Arm" + side)
    draw("Arm%s/Cuff%s" % (side, side), x)
draw("Arm_L/Trim_L", 1.0, 0.1)
draw("Arm_L/Band_L", 1.0, 0.1)
pick("Arm_L/Trim_L")
assert ops.mask.add(sources=str(at("Arm_R/Cuff_R").id)) == FIN
pick("Arm_L/Band_L")
assert ops.mask.add(sources=str(at("Arm_L/Cuff_L").id)) == FIN
symmetrize("Arm_L")
symmetrize("Arm_L")
right = {l.name: l for l in at("Arm_R").children}
assert named("Arm_R/Trim_R") == ["Cuff_L"] and named("Arm_R/Band_R") == ["Cuff_R"], (named("Arm_R/Trim_R"), named("Arm_R/Band_R"))

# One with no side in its name has its group's.
fresh()
for side, x in (("_L", 1.0), ("_R", -1.0)):
    group("Arm" + side)
    draw("Arm%s/Cuff" % side, x)
draw("Trim_L", 1.0, 0.1)
pick("Trim_L")
assert ops.mask.add(sources=str(at("Arm_L/Cuff").id)) == FIN
symmetrize("Trim_L")
at("Arm_R/Cuff").name = "The right one"
assert named("Trim_R") == ["The right one"], named("Trim_R")

# --- The menu's tooltip, where the group there can't hold it ---------------------------------------------------------------
fresh()
for name in ("Face_L", "Face_R"):
    pick("Layer 1")
    assert ops.layer.new_fbf_group() == FIN
    layers.active.name = name
pick("Face_L")
assert ops.layer.new_fbf_vector() == FIN
layers.active.name = "Brow_L"
layers.active.add_curve([(1.0, 0.0), (1.2, 0.0), (1.0, 0.4)], closed=True, fill=True)
brow = layers.active.id
assert _oanim.symmetrize_tells(brow) == "Makes a new one beside Brow_L: Face_R can't hold it", _oanim.symmetrize_tells(brow)
symmetrize(brow)
assert "Brow_R" in inside("Face_L"), [path(l) for l in layers.all()]
assert "to Face_R" not in _oanim.symmetrize_tells(brow) and "in Face_R" not in _oanim.symmetrize_tells(brow), \
    _oanim.symmetrize_tells(brow)

# --- Mirror X carries the order over, numbered names too ----------------------------------------------------------------
fresh()
group("Glove_L")
draw("Glove_L/Base_L", 1.0, 2.0)
symmetrize("Glove_L")
group("Boot_L")
draw("Boot_L/Base_L", 1.0)
draw("Boot_L/Heel_L", 1.0, 1.0)
symmetrize("Boot_L")
pick("Boot_L")
assert ops.layer.mirror_x_set(on="1") == FIN
assert inside("Boot_R") == ["Heel_R", "Base_R 1"], inside("Boot_R")
pick("Boot_L/Base_L")
assert ops.layer.move_up() == FIN
assert inside("Boot_L") == ["Base_L", "Heel_L"] and inside("Boot_R") == ["Base_R 1", "Heel_R"], inside("Boot_R")

# --- A bone's shape is the one in its own group's other side ----------------------------------------------------------------
fresh()
for name, y in (("Glove", 2.0), ("Boot", 0.0)):
    for side, x in (("_L", 1.0), ("_R", -1.0)):
        group(name + side)
        draw("%s%s/Shape%s" % (name, side, side), x, y)
group("Body", bones=True)
places = {path(l): l.id for l in layers.all()}
for name, y in (("Hand_L", 2.0), ("Foot_L", 0.0)):
    bone("Body", name, (1.0, y), (1.0, y - 0.5))
with tempfile.TemporaryDirectory() as folder:
    file = os.path.join(folder, "shapes.oanim")
    assert ops.wm.save_copy(filepath=file) == FIN
    with zipfile.ZipFile(file) as z:
        parts = {n: z.read(n) for n in z.namelist()}
    saved = json.loads(parts["document.json"])
    for b in next(l for l in saved["document"]["layers"] if l["name"] == "Body")["bones"]:
        b["shape"] = "CUSTOM"
        b["shape_layer"] = places["Glove_L/Shape_L" if b["name"] == "Hand_L" else "Boot_L/Shape_L"]
    parts["document.json"] = json.dumps(saved)
    with zipfile.ZipFile(file, "w") as z:
        for n, data in parts.items():
            z.writestr(n, data)
    assert ops.wm.open_mainfile(filepath=file, confirmed="1") == FIN
    layers.active = at("Body")
    at("Body").select_bone("Hand_L")
    at("Body").select_bone("Foot_L", extend=True)
    assert ops.armature.symmetrize() == FIN
    assert ops.wm.save_copy(filepath=file) == FIN
    with zipfile.ZipFile(file) as z:
        saved = json.loads(z.read("document.json"))
shapes = {b["name"]: b.get("shape_layer") for b in next(l for l in saved["document"]["layers"] if l["name"] == "Body")["bones"]}
assert shapes["Hand_R"] == places["Glove_R/Shape_R"], shapes
assert shapes["Foot_R"] == places["Boot_R/Shape_R"], shapes

# --- A new layer goes under what is clipped to it ------------------------------------------------------------------------
for picks, clipped in ((("Face_L/Spot_L", "Face_L/Cheek_L"), False), (("Face_L/Cheek_L",), True)):
    fresh()
    group("Face_L")
    group("Face_R")
    for name, y in (("Jaw", 0.0), ("Cheek", 0.3), ("Spot", 0.4)):
        draw("Face_L/%s_L" % name, 1.0, y)
    for name, y in (("Jaw", 0.0), ("Spot", 0.4)):
        draw("Face_R/%s_R" % name, -1.0, y)
    assert ops.mask.clip_to_below(layer=str(at("Face_L/Spot_L").id), set="1") == FIN
    if clipped:
        assert ops.mask.clip_to_below(layer=str(at("Face_R/Spot_R").id), set="1") == FIN
    symmetrize(*picks)
    assert inside("Face_R") == ["Spot_R", "Cheek_R", "Jaw_R"], (picks, inside("Face_R"))
# Another's clipped layer there stays on what it is clipped to.
fresh()
group("Face_L")
group("Face_R")
draw("Face_L/Jaw_L", 1.0)
draw("Face_L/Cheek_L", 1.0, 0.3)
draw("Face_R/Jaw_R", -1.0)
draw("Face_R/Mole", -1.0, 0.1)
assert ops.mask.clip_to_below(layer=str(at("Face_R/Mole").id), set="1") == FIN
symmetrize("Face_L/Cheek_L")
assert inside("Face_R") == ["Cheek_R", "Mole", "Jaw_R"], inside("Face_R")

print("symmetrize other sides ok")
