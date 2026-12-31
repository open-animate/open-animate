"""A Joint Patch draws two overlapping layers as one shape. One patch is shared by both layers: changed, removed and undone
on both at once. Each line shows outside the other piece; the front one's crease grows as the piece turns, runs on from the
corners between two strands, or ends where a patch shape does; at 0% there is never one. Several layers are patched at once.

The pixel checks need GL: run it in a window too (a private copy).

Run with:  OpenAnimate --background --python tests/test_joint_patch.py
"""

import json
import math
import pathlib
import tempfile
import zipfile

import oanim
from oanim import _oanim

mask = oanim.ops.mask
layers = oanim.data.layers
doc = oanim.data.document
doc.frame_current = 0
DONE, REFUSED = {'FINISHED'}, {'CANCELLED'}


def patches():
    return oanim.data.joint_patches


def find(name):
    return next(l for l in layers.all() if l.name == name)


def pick(*names):
    for l in layers.all():
        l.selected = l.name in names
    layers.active = find(names[-1])


def shape(name, points):
    oanim.ops.layer.new()
    l = layers.active
    l.name = name
    l.add_curve(points, closed=True, fill=True)
    return l


def reach(patch):
    """How long its creases are."""
    return sum(math.dist(a, b) for c in patch["creases"] for a, b in zip(c, c[1:]))


def strip(name, x0, x1):
    """A bar from x0 to x1, 0.4 tall, with points along it."""
    xs = [x0 + (x1 - x0) * k / 4 for k in range(5)]
    return shape(name, [(x, -0.2) for x in xs] + [(x, 0.2) for x in reversed(xs)])


# --- Two bars overlapping in x -0.1..0.1: the later one is in front -----------------------------------------------------
upper = strip("upper", -1.0, 0.1)
lower = strip("lower", -0.1, 1.0)
assert mask.joint_add(layers="upper") == REFUSED, "takes two"
assert mask.joint_add(layers="upper|lower", length="2") == REFUSED, "0 to 1"
assert mask.joint_add(layers="upper|lower", ends="ROUND") == REFUSED
assert mask.joint_add(layers="upper|lower", crease="KNEE") == REFUSED
assert patches() == []
assert mask.joint_add(layers="upper|lower", crease="WHEN_BENT", length="1") == DONE
assert mask.joint_add(layers="lower|upper") == REFUSED, "one patch for a pair"
p, = patches()
assert p["layers"] == ("upper", "lower") and p["front"] == "lower", p
assert (p["length"], p["ends"], p["crease"], p["enabled"], p["render"]) == (1.0, "BRUSH", "WHEN_BENT", True, True), p
assert (p["side"], p["shape"]) == (0.5, ""), p

# Each line hides inside the other's fill, and nowhere else.
assert not lower.line_shows(0.0, 0.0) and lower.line_shows(0.5, 0.1)
assert not upper.line_shows(0.0, 0.0) and upper.line_shows(-0.5, 0.1)
# No crease as they lie on frame 0, and none grows on frames that hold that pose.
assert p["creases"] == [], p["creases"]

# --- The lower one turned past where their overlap was: a crease, longer the more it turns, on the one shared patch ----------------------------------
doc.frame_current = 10
assert oanim.ops.anim.keyframe_toggle(layer=str(lower.id), paths="rotation") == DONE
lengths = []
for turn in (75, 90, 120):
    lower.rotation = turn
    lengths.append(reach(patches()[0]))
assert lower.rotation == 120 and lower.keyed_at(10)
assert 0.0 < lengths[0] < lengths[1] < lengths[2], lengths
turned = patches()[0]["creases"][0]
middle = turned[len(turned) // 2]
assert lower.line_shows(*middle), "the crease shows"

# Less of it with less Length, none at 0 however far it turns.
assert mask.joint_set(layers="upper|lower", length="0.5") == DONE
assert 0.0 < reach(patches()[0]) < lengths[2], (reach(patches()[0]), lengths)
pid = str(patches()[0]["id"])
assert mask.joint_set(patch=pid, length="0") == DONE
for turn in (-170, -90, -20, 20, 90, 170):
    lower.rotation = turn
    assert patches()[0]["creases"] == [], turn
lower.rotation = 90
assert mask.joint_set(patch=pid, length="nan") == REFUSED
assert mask.joint_set(patch=pid, side="1.5") == REFUSED
assert mask.joint_set(patch="999", length="1") == REFUSED
assert mask.joint_set(patch=pid, length="1", ends="FLAT") == DONE
assert patches()[0]["ends"] == "FLAT" and reach(patches()[0]) > 0.0

# Off: both lines whole again.
assert mask.joint_set(patch=pid, enabled="0") == DONE
assert lower.line_shows(0.0, 0.0) and upper.line_shows(0.0, 0.0)
assert not lower.line_shows(0.0, 0.0, render=True), "on in renders still"
assert mask.joint_set(patch=pid, enabled="1") == DONE
# A hidden piece joins nothing.
lower.visible = False
assert upper.line_shows(0.0, 0.0)
lower.visible = True
assert not upper.line_shows(0.0, 0.0)

# --- Undo, and the file ------------------------------------------------------------------------------------------------
before = patches()
assert mask.joint_remove(patch=pid) == DONE
assert patches() == [] and upper.line_shows(0.0, 0.0) and lower.line_shows(0.0, 0.0), "gone from both"
oanim.ops.ed.undo()
assert patches() == before, patches()
with tempfile.TemporaryDirectory() as folder:
    svg = pathlib.Path(folder) / "joint.svg"
    assert oanim.ops.export.svg(filepath=str(svg)) == DONE
    assert "<path" in svg.read_text(encoding="utf-8")
    path = str(pathlib.Path(folder) / "joint.oanim")
    assert oanim.ops.wm.save_as_mainfile(filepath=path) == DONE
    mask.joint_set(patch=pid, length="0.2")
    assert oanim.ops.wm.open_mainfile(filepath=path, confirmed="1") == DONE
    # Saved with its older names, it opens the same.
    made = [("ALWAYS", p["length"]) for p in patches()]
    older = str(pathlib.Path(folder) / "older.oanim")
    with zipfile.ZipFile(path) as now, zipfile.ZipFile(older, "w") as then:
        for name in now.namelist():
            data = now.read(name)
            if name == "document.json":
                saved = json.loads(data)
                for p in saved.get("document", saved)["joint_patches"]:
                    p["crease"] = "STRAND"
                    p["overlap"] = p.pop("length")
                    for new in ("side", "length_keys", "side_keys", "shape"):
                        p.pop(new, None)
                data = json.dumps(saved).encode()
            then.writestr(name, data)
    assert oanim.ops.wm.open_mainfile(filepath=older, confirmed="1") == DONE
    assert [(p["crease"], p["length"]) for p in patches()] == made, patches()
    assert oanim.ops.wm.open_mainfile(filepath=path, confirmed="1") == DONE
layers = oanim.data.layers
doc = oanim.data.document
back, = patches()
assert {k: back[k] for k in back if k not in ("creases", "widths")} == {
    k: before[0][k] for k in back if k not in ("creases", "widths")}, back

# --- Copies: both layers together get a patch of their own, one alone gets none ----------------------------------------
pick("lower")
assert oanim.ops.layer.duplicate() == DONE
assert len(patches()) == 1, "one alone"
oanim.ops.layer.delete()
pick("upper", "lower")
assert oanim.ops.layer.duplicate() == DONE
assert len(patches()) == 2, patches()
assert not set(patches()[1]["layers"]) & {"upper", "lower"}, patches()[1]
assert patches()[1]["ends"] == "FLAT"
assert mask.joint_set(patch=str(patches()[1]["id"]), length="0.3") == DONE
assert patches()[0]["length"] == 1.0, "each its own"
pick("upper", "lower")
assert oanim.ops.layer.copy() == DONE
assert oanim.ops.layer.paste() == DONE
assert len(patches()) == 3 and len({p["id"] for p in patches()}) == 3, patches()

# Deleting either layer takes its patch, and undo brings it back.
pick("upper")
assert oanim.ops.layer.delete() == DONE
assert len(patches()) == 2 and all("upper" not in p["layers"] for p in patches()), patches()
assert find("lower").line_shows(0.0, 0.0)
oanim.ops.ed.undo()
assert len(patches()) == 3

# --- Two strands: the crease runs on from the notch, part of the way ----------------------------------------------------
doc.frame_current = 0
back_lock = shape("back lock", [(5.3, 0.0), (6.0, 0.0), (5.6, 1.0)])
front_lock = shape("front lock", [(5.0, 0.0), (5.6, 0.0), (5.2, 1.0)])
pick("back lock", "front lock")
assert mask.joint_add() == DONE, "the two picked"
p = patches()[-1]
assert p["crease"] == "ALWAYS" and abs(p["length"] - 0.55) < 1e-6 and p["front"] == "front lock", p
crease, = p["creases"]
assert crease[0][1] > crease[-1][1], "down from the corner between them"
wide, = p["widths"]
assert len(wide) == len(crease) and wide[-1] < 0.05 and max(wide) == 1.0, wide
some = reach(p)
mask.joint_set(patch=str(p["id"]), length="1")
assert reach(patches()[-1]) > some * 1.5, (some, reach(patches()[-1]))
mask.joint_set(patch=str(p["id"]), length="0")
assert patches()[-1]["creases"] == []

# --- Turned a little at a time, a crease grows and moves a little at a time and is never gone for a moment --------------
def oval(name, rx, ry):
    """An oval of four points round the middle, which a layer turns about: its outline is read at places far apart."""
    return shape(name, [(rx, 0.0), (0.0, ry), (-rx, 0.0), (0.0, -ry)])


def steps(patch_id, turned, turns):
    """The crease as `turned` goes through the turns: its lengths, and the most its end moves from one to the next."""
    lengths, ends = [], []
    for turn in turns:
        turned.rotation = turn
        made = next(p for p in patches() if p["id"] == patch_id)["creases"]
        lengths.append(sum(math.dist(a, b) for c in made for a, b in zip(c, c[1:])))
        ends.append(made[0][-1] if made else None)
    assert all(ends), [t for t, e in zip(turns, ends) if not e]
    return lengths, max(math.dist(a, b) for a, b in zip(ends, ends[1:]))


doc.frame_current = 0
for crease, length in (("ALWAYS", "0.3"), ("ALWAYS", "0.08"), ("WHEN_BENT", "1")):
    # (At 0.08 its end is hardly clear of the outline.)
    box = shape(f"stem {crease} {length}", [(-0.35, -1.1), (0.1, -1.1), (0.1, -0.5), (-0.35, -0.5)])
    ball = oval(f"ball {crease} {length}", 1.2, 0.75)
    pick(box.name, ball.name)
    assert mask.joint_add(crease=crease, length=length, side="0") == DONE
    pid = patches()[-1]["id"]
    doc.frame_current = 10
    assert oanim.ops.anim.keyframe_toggle(layer=str(ball.id), paths="rotation") == DONE
    # A quarter of a degree a time: nothing on the oval's edge moves more than 0.006.
    turns = [5.0 + 0.25 * i for i in range(100)]
    lengths, moved = steps(pid, ball, turns)
    print(crease, length, "lengths %.3f..%.3f, its end moved %.4f at most" % (min(lengths), max(lengths), moved))
    assert moved < 0.006, (crease, length, moved)
    doc.frame_current = 0

# --- Side: which corner the crease grows from ---------------------------------------------------------------------------
assert oanim.ops.wm.read_homefile(confirmed="1") == DONE
layers, doc = oanim.data.layers, oanim.data.document
doc.frame_current = 0
stem = shape("stem", [(-0.3, -1.1), (0.3, -1.1), (0.3, -0.4), (-0.3, -0.4)])
ball = oval("ball", 1.0, 0.75)
pick("stem", "ball")
assert mask.joint_add(crease="ALWAYS", length="0.5") == DONE
p, = patches()
assert p["side"] == 0.5, "two corners alike get a crease each"
pid = str(p["id"])


def by_side():
    """How long the crease from the left corner is, and the one from the right."""
    out = {-1: 0.0, 1: 0.0}
    for c in patches()[0]["creases"]:
        out[-1 if c[0][0] < 0.0 else 1] += sum(math.dist(a, b) for a, b in zip(c, c[1:]))
    return out[-1], out[1]


left, right = by_side()
assert left > 0.05 and abs(left - right) < 0.01, (left, right)
mask.joint_set(patch=pid, side="0")
assert by_side()[1] == 0.0 and abs(by_side()[0] - left) < 0.01, (by_side(), left)
mask.joint_set(patch=pid, side="1")
assert by_side()[0] == 0.0 and abs(by_side()[1] - right) < 0.01, (by_side(), right)
mask.joint_set(patch=pid, side="0.25")
assert abs(by_side()[1] - right * 0.5) < 0.02 and abs(by_side()[0] - left) < 0.01, (by_side(), left, right)

# Its crease shrinks away as Length goes down, and at 100% goes all the way across, its tip under the outline there.
mask.joint_set(patch=pid, side="0")
longs = []
for k in range(0, 101, 2):
    mask.joint_set(patch=pid, length=str(k / 100))
    longs.append(by_side()[0])
assert longs[0] == 0.0 and all(a <= b + 1e-5 for a, b in zip(longs, longs[1:])), longs
assert max(b - a for a, b in zip(longs, longs[1:])) < 0.1, "no jump on the way"

# --- Length and Side are keyed ------------------------------------------------------------------------------------------
mask.joint_set(patch=pid, length="0.5", side="0.5")
held, other = (stem, ball) if p["layers"][0] == "stem" else (ball, stem)
path = f"joint_patches[{pid}].side"
doc.frame_current = 10
assert oanim.ops.anim.keyframe_toggle(layer=str(held.id), paths=path) == DONE
assert mask.joint_set(patch=pid, side="1") == DONE
doc.frame_current = 20
assert patches()[0]["side"] == 1.0
assert mask.joint_set(patch=pid, side="0") == DONE
assert held.keyed_at(20), "once keyed, a change keys"
doc.frame_current = 10
assert patches()[0]["side"] == 1.0, patches()[0]
doc.frame_current = 20
assert patches()[0]["side"] == 0.0, patches()[0]
doc.frame_current = 15
assert 0.0 < patches()[0]["side"] < 1.0, patches()[0]
between = patches()[0]["side"]
with tempfile.TemporaryDirectory() as folder:
    path = str(pathlib.Path(folder) / "keyed.oanim")
    assert oanim.ops.wm.save_as_mainfile(filepath=path) == DONE
    assert oanim.ops.wm.open_mainfile(filepath=path, confirmed="1") == DONE
layers, doc = oanim.data.layers, oanim.data.document
doc.frame_current = 15
assert abs(patches()[0]["side"] - between) < 1e-6, "its keys are saved"
# A copy of the two has keys of its own.
pick("stem", "ball")
assert oanim.ops.layer.duplicate() == DONE
assert len(patches()) == 2 and abs(patches()[1]["side"] - between) < 1e-6, patches()[1]
doc.frame_current = 10
assert patches()[1]["side"] == 1.0, patches()[1]

# --- Always: the crease's tip keeps its place on the front piece ---------------------------------------------------------
assert oanim.ops.wm.read_homefile(confirmed="1") == DONE
layers, doc = oanim.data.layers, oanim.data.document
doc.frame_current = 0
under = shape("under", [(0.3, 0.0), (1.0, 0.0), (0.6, 1.0)])
over = shape("over", [(0.0, 0.0), (0.6, 0.0), (0.2, 1.0)])
pick("under", "over")
assert mask.joint_add(crease="ALWAYS", length="0.5") == DONE
tip = patches()[0]["creases"][0][-1]
doc.frame_current = 10
assert oanim.ops.anim.keyframe_toggle(layer=str(under.id), paths="position") == DONE
tips, corners = [], []
for k in range(60):
    under.location_x = 0.001 * k
    made, = patches()[0]["creases"]
    tips.append(made[-1])
    corners.append(made[0])
assert max(math.dist(tip, t) for t in tips) < 2e-4, max(math.dist(tip, t) for t in tips)
assert math.dist(corners[0], corners[-1]) > 0.02, "the corner end moves"
assert max(math.dist(a, b) for a, b in zip(corners, corners[1:])) < 0.004, "smoothly"

# --- Only corners get a crease: none where one outline runs straight on into the other ------------------------------------
assert oanim.ops.wm.read_homefile(confirmed="1") == DONE
layers, doc = oanim.data.layers, oanim.data.document
doc.frame_current = 0


def box(name, corner, other):
    """A box with straight sides."""
    oanim.ops.layer.new()
    l = layers.active
    l.name = name
    assert l.add_primitive("BOX", [corner, other], fill=True)
    return l


box("one", (-1.0, 0.0), (0.1, 0.4))
two = box("two", (-0.2, 0.0), (1.0, 0.4))
pick("one", "two")
assert mask.joint_add(crease="ALWAYS", length="0.5", side="0.5") == DONE


def at_middle():
    """How long the crease is that starts where their lower sides cross, at the middle."""
    return sum(sum(math.dist(a, b) for a, b in zip(c, c[1:])) for c in patches()[0]["creases"]
               if min(math.hypot(*q) for q in c) < 0.004)


longs = []
for turn in range(1, 41):
    two.rotation = -turn
    longs.append(at_middle())
assert max(longs[:7]) == 0.0 and longs[25] > 0.02, longs
assert all(b > 0.0 for b in longs[12:]), longs

# --- A crease already thin at its corner, its taper starting back in the outline: the other line's end is no wider ---------
assert oanim.ops.wm.read_homefile(confirmed="1") == DONE
layers, doc = oanim.data.layers, oanim.data.document
doc.frame_current = 0
bar, post = box("bar", (-1.0, -0.2), (0.0, 0.2)), box("post", (-0.2, -1.0), (0.4, 0.1))
pick("post")
oanim.ops.mesh.select_all()
assert oanim.ops.brush.preset_load(preset="Tapered", library="1", target="SHAPES") == DONE
for l in (bar, post):
    l.set_shape_style(0, fill=(1.0, 1.0, 1.0, 1.0), line=(0.0, 0.0, 0.0, 1.0), line_width=0.1)
assert mask.joint_add(layers="bar|post", crease="ALWAYS", length="0.3", side="0.5") == DONE
p, = patches()
thin = next(w[0] for c, w in zip(p["creases"], p["widths"]) if math.dist(c[0], (0.0, 0.1)) < 0.01)
assert 0.5 < thin < 0.95, thin
assert _oanim.layer_line_width(bar.id, 0.0, 0.101) < thin + 0.05, "its end would stick out past the crease"
assert _oanim.layer_line_width(bar.id, 0.0, 0.15) == 1.0, "whole again right after"

# --- A full turn: no jumps, not even past 180 degrees --------------------------------------------------------------------
assert oanim.ops.wm.read_homefile(confirmed="1") == DONE
layers, doc = oanim.data.layers, oanim.data.document
doc.frame_current = 0


def limb(name, y0, y1):
    """An upright bar with a round end at the joint, which is at the middle."""
    ring = [(0.2 * math.cos(a), 0.2 * math.sin(a)) for a in (math.pi * k / 8 for k in range(9))]
    end = [(x, y if y1 < 0 else -y) for x, y in ring]
    return shape(name, end + [(-0.2, y1), (0.2, y1)])


limb("top", 0.0, 1.0)
low = limb("low", 0.0, -1.0)
pick("top", "low")
assert mask.joint_add(crease="WHEN_BENT", length="1") == DONE
doc.frame_current = 10
assert oanim.ops.anim.keyframe_toggle(layer=str(low.id), paths="rotation") == DONE
runs = []
for k in range(0, 361, 2):
    low.rotation = k
    runs.append(reach(patches()[0]))
assert runs[0] < 0.02 and runs[45] > 0.1, (runs[0], runs[45])
jump = max(abs(a - b) for a, b in zip(runs[2:88] + runs[93:178], runs[3:89] + runs[94:179]))
assert jump < 0.06, (jump, runs)

# --- Three pieces meeting in one spot: a crease that goes under another one stops there, and no loose bits ----------------
assert oanim.ops.wm.read_homefile(confirmed="1") == DONE
layers, doc = oanim.data.layers, oanim.data.document
doc.frame_current = 0
locks = [shape(f"lock {k}", [(x, 1.0), (x + 0.6, 1.0), (x + 0.3 + d, 0.0)])
         for k, (x, d) in enumerate(((0.0, -0.2), (0.35, 0.0), (0.7, 0.2)))]
far_off = shape("far off", [(-0.9, -0.9), (-0.7, -0.9), (-0.8, -0.7)])
pick("lock 0", "lock 1", "lock 2", "far off")
assert mask.joint_add(crease="ALWAYS", length="0.5") == DONE
found = {frozenset(p["layers"]) for p in patches()}
assert frozenset(("lock 0", "lock 1")) in found and frozenset(("lock 1", "lock 2")) in found, found
assert not any("far off" in pair for pair in found), "only those that overlap"
for p in patches():
    for c in p["creases"]:
        assert sum(math.dist(a, b) for a, b in zip(c, c[1:])) > 0.02, "no loose bits"
pick("lock 0", "lock 1", "lock 2", "far off")
assert mask.joint_add() == REFUSED, "all have one"
oanim.ops.ed.undo()
assert patches() == [], "one step for them all"

# Only those of one colour, unless told otherwise.
locks[2].set_shape_style(0, fill=(0.2, 0.4, 0.9, 1.0))
pick("lock 0", "lock 1", "lock 2")
assert mask.joint_add() == DONE
assert {frozenset(p["layers"]) for p in patches()} == {frozenset(("lock 0", "lock 1"))}, patches()
assert mask.joint_add(same_colour="0") == DONE
assert frozenset(("lock 1", "lock 2")) in {frozenset(p["layers"]) for p in patches()}, patches()

# --- A crease that runs in under a third patched piece ends at that one's line; with none there it goes on ----------------
ends = {}
for tip in (0.45, 0.55, None):
    assert oanim.ops.wm.read_homefile(confirmed="1") == DONE
    layers, doc = oanim.data.layers, oanim.data.document
    doc.frame_current = 0
    shape("under", [(0.0, 1.0), (0.6, 1.0), (0.1, 0.0)])
    shape("over", [(0.35, 1.0), (0.95, 1.0), (0.65, 0.0)])
    pick("under", "over")
    assert mask.joint_add(crease="ALWAYS", length="0.5") == DONE
    if tip is not None:
        shape("third", [(0.05, 1.0), (0.5, 1.0), (0.3, tip)])
        pick("under", "over", "third")
        assert mask.joint_add(crease="ALWAYS", length="0") == DONE
    crease, = [p["creases"][0] for p in patches() if set(p["layers"]) == {"under", "over"}]
    ends[tip] = crease[-1][1]
assert abs(ends[0.45] - 0.45) < 0.01 and abs(ends[0.55] - 0.55) < 0.01 and ends[None] > 0.62, ends

# --- A patch shape: joined inside it, drawn as usual outside -------------------------------------------------------------
assert oanim.ops.wm.read_homefile(confirmed="1") == DONE
layers, doc = oanim.data.layers, oanim.data.document
doc.frame_current = 0
bar = box("bar", (-1.0, -0.2), (0.1, 0.2))
post = box("post", (-0.1, -1.0), (0.3, 0.5))
assert mask.joint_add(layers="bar|post", crease="SHAPE") == DONE
p, = patches()
made = find(p["shape"])
assert p["crease"] == "SHAPE" and made.name == "post Patch Shape", p
assert not any(post.line_shows(-0.1, y) for y in (-0.15, 0.0, 0.15)), "joined under the whole circle"
# Smaller, moved up: joined only at the top.
assert mask.joint_set(patch=str(p["id"]), shape="bar") == REFUSED, "not one of the two"
small = box("small", (-0.4, 0.1), (0.4, 0.6))
assert mask.joint_set(patch=str(p["id"]), shape="small") == DONE
assert not any(l.name == "post Patch Shape" for l in layers.all()), "the one it had goes"
assert not post.line_shows(-0.1, 0.17), "joined inside"
assert post.line_shows(-0.1, -0.1) and post.line_shows(-0.1, 0.05), "drawn as usual outside"
# When Bent again keeps the shape for later; deleting it leaves the patch a crease of its own.
assert mask.joint_set(patch=str(p["id"]), crease="ALWAYS") == DONE
assert patches()[0]["shape"] == "small"
assert mask.joint_set(patch=str(p["id"]), crease="SHAPE") == DONE
pick("small")
assert oanim.ops.layer.delete() == DONE
assert patches()[0]["crease"] != "SHAPE" and patches()[0]["shape"] == "", patches()[0]
oanim.ops.ed.undo()
assert patches()[0]["crease"] == "SHAPE" and patches()[0]["shape"] == "small", patches()[0]
with tempfile.TemporaryDirectory() as folder:
    path = str(pathlib.Path(folder) / "shaped.oanim")
    assert oanim.ops.wm.save_as_mainfile(filepath=path) == DONE
    assert oanim.ops.wm.open_mainfile(filepath=path, confirmed="1") == DONE
    svg = pathlib.Path(folder) / "shaped.svg"
    assert oanim.ops.export.svg(filepath=str(svg)) == DONE
    assert "small" not in svg.read_text(encoding="utf-8"), "a patch shape is never exported"
layers, doc = oanim.data.layers, oanim.data.document
assert patches()[0]["shape"] == "small" and not find("post").line_shows(-0.1, 0.17)
# So does deleting either of the two layers, and undo brings it all back.
for name in patches()[0]["layers"]:
    pick(name)
    assert oanim.ops.layer.delete() == DONE
    assert not patches() and not any(l.name == "small" for l in layers.all()), (name, patches())
    oanim.ops.ed.undo()
    assert patches()[0]["shape"] == "small", (name, patches())
# Removing the patch takes its shape along.
assert mask.joint_remove(patch=str(patches()[0]["id"])) == DONE
assert not any(l.name == "small" for l in layers.all())

# A painted layer can't be joined.
oanim.ops.layer.new_raster()
assert mask.joint_add(layers=f"{layers.active.name}|post") == REFUSED

# --- A piece bent by an Envelope deform, whose line is drawn by its edges, is cut as any other on every frame ------------


def bent_pair(kind):
    """A bar bent up at its middle on frame 6 by a line along it or by a cage round it, over a post."""
    assert oanim.ops.wm.read_homefile(confirmed="1") == DONE
    layers, doc = oanim.data.layers, oanim.data.document
    doc.frame_current = 0
    post = box("post", (0.1, -0.6), (0.3, 0.6))
    bar = strip("bar", -0.6, 0.2)
    for l in (post, bar):
        l.set_shape_style(0, fill=(1.0, 1.0, 1.0, 1.0), line=(0.0, 0.0, 0.0, 1.0), line_width=0.02)
    pick("bar")
    assert oanim.ops.object.modifier_add(type=kind) == DONE
    oanim.ops.layer.new()
    by = layers.active
    by.name = "by"
    if kind == "CURVE_DEFORM":
        by.add_curve([(-0.7, 0.0), (-0.2, 0.0), (0.3, 0.0)], fill=False)
        bar.modifier_set(0, layer="by", shape=by.shapes[0][0], curve_method="ENVELOPE")
    else:
        by.add_curve([(-0.7, -0.3), (-0.2, -0.3), (0.3, -0.3), (0.3, 0.3), (-0.2, 0.3), (-0.7, 0.3)], closed=True, fill=False)
        bar.modifier_set(0, layer="by", shape=by.shapes[0][0], cage_method="ENVELOPE")
    by.visible = by.render_visible = False
    doc.frame_current = 6
    for i in ((1,) if kind == "CURVE_DEFORM" else (1, 4)):
        x, y = by.points[i][:2]
        by.set_point(i, (x, y + 0.15))
    return bar


for kind in ("CURVE_DEFORM", "CAGE_DEFORM"):
    bar = bent_pair(kind)
    doc = oanim.data.document
    assert bar.evaluated_line_edges(0, render=True), (kind, "its line is drawn by its edges")
    assert mask.joint_add(layers="post|bar", crease="ALWAYS", length="0") == DONE
    pid = patches()[0]["id"]
    for frame in (0, 3, 6):
        doc.frame_current = frame
        for render in (False, True):
            assert not bar.evaluated_line_edges(0, render=render), (kind, frame, "its line can be cut")
    # The patch off in the viewport, or the other piece hidden: by its edges again.
    assert mask.joint_set(patch=str(pid), enabled="0") == DONE
    assert bar.evaluated_line_edges(0) and not bar.evaluated_line_edges(0, render=True), (kind, "off in the viewport alone")
    assert mask.joint_set(patch=str(pid), enabled="1") == DONE
    find("post").visible = False
    assert bar.evaluated_line_edges(0), (kind, "nothing shown to join")

# --- A short crease ends round on every frame, never a stubby arrow on some of them (pixels) ----------------------------
W, ZOOM, WIDE = 400, 400.0, 0.08
if _oanim.render_kept(W, W, ZOOM, 0.0, 0.0) is None:
    print("joint patch: pixel checks skipped (no GL in a background run)")
else:
    assert oanim.ops.wm.read_homefile(confirmed="1") == DONE
    doc = oanim.data.document
    doc.frame_current = 0
    stem = shape("stem", [(-0.35, -1.1), (0.1, -1.1), (0.1, -0.5), (-0.35, -0.5)])
    ball = oval("ball", 1.2, 0.75)
    for l in (stem, ball):
        l.set_shape_style(0, fill=(1.0, 1.0, 1.0, 1.0), line=(0.0, 0.0, 0.0, 1.0), line_width=WIDE)
    pick("stem", "ball")
    assert mask.joint_add(crease="ALWAYS", length="0.3", side="0") == DONE
    pid = patches()[-1]["id"]
    doc.frame_current = 10
    assert oanim.ops.anim.keyframe_toggle(layer=str(ball.id), paths="rotation") == DONE
    shares = []
    for turn in range(6, 26, 2):
        ball.rotation = turn
        x, y = patches()[0]["creases"][0][-1]
        pixels, _ = _oanim.render_kept(W, W, ZOOM, x, y, fresh=True, touch=True)
        # How much of its width it has a quarter of that in from its end (a round one 0.87); it goes to the right.
        column = W // 2 - round(WIDE * 0.25 * ZOOM)
        dark = sum(pixels[(row * W + column) * 4 + 3] > 128 and pixels[(row * W + column) * 4] < 128
                   for row in range(W // 2 - 30, W // 2 + 30))
        shares.append(dark / (WIDE * ZOOM))
    print("joint patch: its end's shares", [round(v, 2) for v in shares])
    assert min(shares) > 0.75 and max(shares) - min(shares) < 0.12, shares

    def picture(zoom=300.0, x=0.0, y=0.0):
        pixels, _ = _oanim.render_kept(W, W, zoom, x, y, fresh=True, touch=True)
        return pixels

    def dark(pixels, col, row):
        at = (row * W + col) * 4
        return pixels[at + 3] > 128 and pixels[at] < 100

    # A patch shape is never in the picture, and the two are joined only inside it: a bar over a post, the post's left
    # edge gone where the shape covers it, there below.
    assert oanim.ops.wm.read_homefile(confirmed="1") == DONE
    layers, doc = oanim.data.layers, oanim.data.document
    doc.frame_current = 0
    both = [box("bar", (-0.6, -0.2), (0.1, 0.2)), box("post", (-0.1, -0.6), (0.3, 0.6))]
    for l in both:
        l.set_shape_style(0, fill=(1.0, 1.0, 1.0, 1.0), line=(0.0, 0.0, 0.0, 1.0), line_width=0.02)
    small = box("small", (-0.4, 0.0), (0.4, 0.5))
    small.set_shape_style(0, fill=(1.0, 0.0, 0.0, 1.0), line=(0.0, 0.0, 0.0, 1.0), line_width=0.02)
    assert mask.joint_add(layers="bar|post", crease="SHAPE", shape="small") == DONE
    pixels = picture()
    red = sum(pixels[i] > 200 and pixels[i + 1] < 80 and pixels[i + 3] > 128 for i in range(0, W * W * 4, 4))
    assert red == 0, "the patch shape shows"
    across = range(W // 2 - 40, W // 2 - 20)

    def row_of(y):
        # (Row 0 is the bottom or the top one: whichever the bar's own line is on.)
        return round(W / 2 + y * 300.0)

    edge = {y: any(dark(pixels, c, row_of(y)) for c in across) for y in (0.1, -0.1)}
    print("joint patch: the post's edge inside and outside the shape", edge)
    assert sorted(edge.values()) == [False, True], edge

    # Bent by an Envelope deform, the bar's end shows nowhere inside the post, on frame 0 or bent.
    for kind in ("CURVE_DEFORM", "CAGE_DEFORM"):
        bar = bent_pair(kind)
        doc = oanim.data.document

        def inside():
            """The dark pixels well inside the post, round where the bar ends in it."""
            pixels = picture()
            return sum(dark(pixels, c, r) for c in range(W // 2 + 40, W // 2 + 80) for r in range(W // 2 - 100, W // 2 + 101))

        for frame in (0, 6):
            doc.frame_current = frame
            before = inside()
            assert mask.joint_add(layers="post|bar", crease="ALWAYS", length="0") == DONE
            after = inside()
            print("joint patch: dark inside the post", kind, frame, before, after)
            assert before > 200 and after == 0, (kind, frame, before, after)
            assert mask.joint_remove(patch=str(patches()[0]["id"])) == DONE

print("joint patch ok")
