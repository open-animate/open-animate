"""A bone flipped by a pose (its width or its length keyed below 0) flips what hangs from it, as one flipped on frame 0 does.

- A posed flip gives the picture a flip on frame 0 gives: bones down the chain, drawings on them, a bone layer inside.
- With a constraint on a bone below, the flipped rig is the mirror image of the same pose unflipped.
- Springs on one swing as the mirror image too.
- A stretch still stays with its bone, flipped or not.
- A bone that doesn't take its parent's size isn't flipped by it, whichever way the parent points.
- Subdivide leaves a flipped bone's pose as it was.

Run with:  OpenAnimate --background --python tests/test_posed_flip.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}


def named(name):
    return next(l for l in layers.all() if l.name == name)


def new_rig(bones):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    for name, head, tail, parent in bones:
        assert ops.armature.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]),
                                     tail_y=repr(tail[1]), parent=parent) == FIN
        ops.armature.select_none()
    layers.active = named("Rig")


def look(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def bone(name):
    return next(b for b in named("Rig").bones if b["name"] == name)


def ends(name):
    b = bone(name)
    return b["head"], b["tail"]


def near(a, b, what, most=1e-4):
    for p, q in zip(a, b):
        assert math.dist(p, q) < most, (what, a, b)


CHAIN = (("Root", (0.1, 0.2), (0.4, 0.6), ""), ("Arm", (0.4, 0.6), (0.9, 0.7), "Root"), ("Hand", (0.9, 0.7), (1.0, 1.1), "Arm"))


def chain(frame, scale, **relations):
    """The chain with a drawing on Hand, its root sized on `frame`: where Arm, Hand and the drawing's corners are."""
    new_rig(CHAIN)
    assert ops.layer.new() == FIN
    layers.active.name = "Art"
    assert layers.active.add_primitive("BOX", [(0.95, 0.8), (1.2, 1.0)])
    if named("Art").parent is None:
        assert ops.layer.move_to_group(group=str(named("Rig").id)) == FIN
    layers.active = named("Art")
    assert ops.layer.parent_bone_set(bone="Hand") == FIN
    layers.active = named("Rig")
    for name in ("Arm",) if relations else ():
        assert ops.armature.bone_relations_set(bone=name, **relations) == FIN
    doc.frame_current = frame
    named("Rig").bone_set("Root", scale=scale)
    if frame:
        look(frame)
    return ends("Arm"), ends("Hand"), [tuple(p[:2]) for p in named("Art").shown()[0]]


# --- As on frame 0 ----------------------------------------------------------------------------------------------------------
for scale in ((-1, 1), (1, -1), (-1, -1), (-1.5, 1.5), (1.4, -1.4)):
    rest, posed = chain(0, scale), chain(10, scale)
    for a, b, what in zip(rest[:2], posed[:2], ("Arm", "Hand")):
        near(a, b, ("as on frame 0", scale, what))

# The drawing goes with its bone: each corner as far from Hand's ends as at rest.
plain = chain(10, (1, 1))
for scale in ((-1, 1), (1, -1), (-1, -1)):
    posed = chain(10, scale)
    for p, q in zip(plain[2], posed[2]):
        for i in (0, 1):
            assert abs(math.dist(p, plain[1][i]) - math.dist(q, posed[1][i])) < 1e-4, ("the drawing", scale, i)

# --- A stretch stays with its bone, flipped too -----------------------------------------------------------------------------
for scale in ((-1, 1.6), (1, -1.6), (-1, -1.6)):
    posed = chain(10, scale)
    for was, now in zip(plain[:2], posed[:2]):
        assert abs(math.dist(*was) - math.dist(*now)) < 1e-4, ("its length kept", scale, was, now)
    root = ends("Root")
    assert math.dist(root[1], posed[0][0]) < 1e-4, ("still on the tip", scale, root, posed[0])

# A bone resting a little before the tip, or after the head, stays as far from that end.
for at in (0.1, 0.9):
    far = {}
    for scale in ((1, 1), (1, 1.6), (1, -1.6), (-1, -1.6)):
        head = (0.1 + 0.3 * at, 0.2 + 0.4 * at)
        new_rig((("Root", (0.1, 0.2), (0.4, 0.6), ""), ("Twig", head, (head[0] + 0.3, head[1]), "Root")))
        assert bone("Twig")["keep_end_distance"]
        doc.frame_current = 10
        named("Rig").bone_set("Root", scale=scale)
        look(10)
        far[scale] = math.dist(ends("Root")[at > 0.5], ends("Twig")[0])
    assert max(abs(d - 0.05) for d in far.values()) < 1e-4, ("as far from the end", at, far)

# --- Not taking its parent's size, it isn't flipped, whichever way the parent points -------------------------------------------
posed = chain(10, (-1, 1), inherit_scale="NONE")
near(posed[0], plain[0], "no size taken: the arm points as it did")
near(posed[1], plain[1], "no size taken: the hand too")

# --- The mirror image under every constraint ------------------------------------------------------------------------------------
ARM = (("Root", (0, -1), (0, -0.5), ""), ("Arm", (0, 0), (0.8, 0.2), "Root"), ("Hand", (0.8, 0.2), (1.3, 0.3), "Arm"),
       ("Goal", (1, 2), (1.3, 2), "Root"))


def constrained(kind, values, scale):
    new_rig(ARM)
    if kind:
        assert ops.armature.constraint_add(bone="Hand", type=kind) == FIN
        if values:
            named("Rig").bone_constraint_set("Hand", 0, **values)
    doc.frame_current = 12
    for name, by in (("Arm", 0.5), ("Goal", 0.4), ("Hand", 0.6)):
        named("Rig").bone_set(name, angle=bone(name)["angle"] + by)
    at = bone("Goal")["position"]
    named("Rig").bone_set("Goal", position=(at[0] + 0.3, at[1] - 0.6))
    named("Rig").bone_set("Root", scale=scale)
    look(12)
    return {n: ends(n) for n in ("Arm", "Hand", "Goal")}


for kind, values in ((None, None), ("TRACK_TO", {"target": "Goal"}), ("TRACK_TO", {"target": "Goal", "influence": 0.5}),
                     ("STRETCH_TO", {"target": "Goal"}), ("COPY_ROTATION", {"target": "Goal"}), ("LIMIT_ANGLE", {"min_angle": -0.1, "max_angle": 0.1})):
    as_is, flipped = constrained(kind, values, (1, 1)), constrained(kind, values, (-1, 1))
    for name in as_is:
        near([(-p[0], p[1]) for p in as_is[name]], flipped[name], ("the mirror image", kind, values, name))

# --- A foot not taking the leg's turn --------------------------------------------------------------------------------------------
LEG = (("Hips", (0, 0.5), (0, 0), ""), ("Thigh", (0, 0), (0.4, -1), "Hips"), ("Calf", (0.4, -1), (0, -2), "Thigh"),
       ("Foot", (0, -2), (0.5, -2.1), "Calf"))


def stood(scale, turn, inherit_scale="FULL", within=False):
    new_rig(LEG[:3] if within else LEG)
    if within:
        # The foot in a bone layer inside the leg's, hung from its calf.
        assert ops.layer.new_bone() == FIN
        layers.active.name = "Inner"
        assert ops.layer.move_to_group(group=str(named("Rig").id)) == FIN
        layers.active = named("Inner")
        assert ops.armature.bone_add(name="Foot", head_x="0", head_y="-2", tail_x="0.5", tail_y="-2.1") == FIN
        assert ops.armature.bone_parent_set(bone="Foot", parent="Calf", parent_layer=str(named("Rig").id)) == FIN
    assert ops.armature.bone_relations_set(bone="Foot", inherit_rotation="0", inherit_scale=inherit_scale) == FIN
    layers.active = named("Rig")
    doc.frame_current = 12
    for name, by in (("Hips", turn), ("Thigh", 0.5), ("Calf", -0.8)):
        named("Rig").bone_set(name, angle=bone(name)["angle"] + by)
    named("Rig").bone_set("Hips", scale=scale)
    look(12)
    head, tail = ends("Foot") if not within else next((b["head"], b["tail"]) for b in named("Inner").bones)
    return tail[0] - head[0], tail[1] - head[1]


for within in (False, True):
    for turn in (0, 0.3):
        near([(0.5, -0.1)], [stood((1, 1), turn, within=within)], "it points as it rests")
        near([(-0.5, -0.1)], [stood((-1, 1), turn, within=within)], ("flipped with the hips, turned by nothing", within, turn))
        near([(0.5, 0.1)], [stood((1, -1), turn, within=within)], ("flipped along the hips", within, turn))
    for scale in ((-1, 1), (1, -1)):
        near([(0.5, -0.1)], [stood(scale, 0.3, "NONE", within)], ("not its size either: as it rests", within, scale))

# --- Springs swing as the mirror image too --------------------------------------------------------------------------------------
def swing(scale):
    new_rig(ARM)
    assert ops.armature.constraint_add(bone="Hand", type="DYNAMICS") == FIN
    doc.frame_current = 1
    named("Rig").bone_set("Root", scale=scale)
    doc.frame_current = 5
    named("Rig").bone_set("Arm", angle=bone("Arm")["angle"] + 0.8)
    shown = []
    for frame in range(16):
        doc.frame_current = frame
        shown.append(ends("Hand"))
    return shown[1:]


# (A hair off 1, so both are keyed on the same frames.)
as_is, flipped = swing((1.0001, 1)), swing((-1.0001, 1))
assert max(math.dist(p[1], as_is[0][1]) for p in as_is) > 0.1, "it swings"
for frame, (p, q) in enumerate(zip(as_is, flipped), 1):
    near([(-x, y) for x, y in p], q, ("springs", frame), 1e-3)

# --- Subdivide: the pose stays ------------------------------------------------------------------------------------------------
for scale in ((-1, 1), (1, -1), (-1, 1.6), (-1.3, -1.3)):
    chain(10, scale)
    was = ends("Hand"), ends("Arm")
    doc.frame_current = 0
    named("Rig").select_bone("Root")
    assert ops.armature.subdivide(number_cuts="2") == FIN
    look(10)
    near((*was[0], *was[1]), (*ends("Hand"), *ends("Arm")), ("Subdivide", scale), 1e-3)

print("Posed flip tests passed")
