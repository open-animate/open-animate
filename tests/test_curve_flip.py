"""A bendy bone flipped by a pose (it, or a bone it hangs from, with a width or length keyed below 0) shows the mirror
image of what it shows unflipped: its curve, its handles and every drawing with Deform: Curve on it or on its chain.

- However its handles are: lined up, broken, at a joint or at a free end, bent on frame 0 or posed.
- A handle dragged while flipped goes where it is dragged, as its mirror image unflipped does, and is stored the same.
- With only the child at a joint flipped, the parent keeps its curve and the joint stays smooth.
- Flipped on frame 0, nothing moves there; stretched, nothing flips.

Run with:  OpenAnimate --background --python tests/test_curve_flip.py
"""

import math

import _oanim
import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}
BENT = 10
SHAPE = [(-0.2, -0.1), (0.3, -0.12), (0.6, -0.1), (1.3, -0.1), (1.3, 0.25), (0.7, 0.2), (0.2, 0.3)]
DRAWINGS = ("One", "Chain", "End")
ARMS = ("Arm", "Hand")


def named(name):
    return next(l for l in layers.all() if l.name == name)


def look(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def rig(body_joined=False):
    """Body, and from its tip Arm and Hand joined end to end along X, with a drawing on Arm, on both, and hung from the
    tail of both."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.auto_freeze_keys = False
    doc.frame_current = 0
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    for name, head, tail, parent in (("Body", (0, -0.5), (0, 0), ""), ("Arm", (0, 0), (0.5, 0), "Body"),
                                     ("Hand", (0.5, 0), (1, 0), "Arm")):
        assert ops.armature.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]),
                                     tail_y=repr(tail[1]), parent=parent) == FIN
        if name == "Hand" or body_joined and parent:
            assert ops.armature.bone_relations_set(bone=name, connected="1") == FIN
        if name != "Body" or body_joined:
            assert ops.armature.bendy_set(bone=name, bendy="1") == FIN
        ops.armature.select_none()
    for name in DRAWINGS:
        layers.active = named("Rig")
        assert ops.layer.new() == FIN
        layers.active.name = name
        layers.active.add_curve(SHAPE, closed=True, fill=True)
        if named(name).parent is None:
            assert ops.layer.move_to_group(group=str(named("Rig").id)) == FIN
        layers.active = named(name)
        assert ops.layer.parent_bone_set(bone="Arm", deform="CURVE") == FIN
        if name != "One":
            assert ops.layer.parent_bone_set(chain_end="Hand") == FIN
        if name == "End":
            assert ops.layer.parent_bone_set(tail="1") == FIN
    layers.active = named("Rig")


def drag(bone, end, at, alone=False, mirror=False):
    x, y = (-at[0] if mirror else at[0]), at[1]
    assert ops.armature.curve_handle_set(bone=bone, end=end, x=repr(x), y=repr(y), alone="1" if alone else "0") == FIN
    layers.active = named("Rig")


def turn(bone, by):
    b = next(b for b in named("Rig").bones if b["name"] == bone)
    named("Rig").bone_set(bone, angle=b["angle"] + by)


def shows(frame):
    look(frame)
    rig_id = named("Rig").id
    out = {name: [tuple(p[:2]) for p in named(name).shown()[0]] for name in DRAWINGS}
    out.update({name: [tuple(p) for p in _oanim.bone_curve_controls(rig_id, name, False)] for name in ARMS})
    return out


def same(want, got, what, reflect=lambda p: p, only=None):
    for name in only or want:
        for p, q in zip(want[name], got[name]):
            p = reflect(p)
            assert math.dist(p, q) < 2e-3, (what, name, "is at", q, "not", p)


def across(p):
    return (-p[0], p[1])


# Each way of bending the curve, what is done to the rig.
def straight(m):
    pass


def lined(m):
    drag("Hand", "HEAD", (0.65, 0.12), mirror=m)


def joint_broken(m):
    drag("Arm", "TAIL", (0.35, 0.15), alone=True, mirror=m)
    drag("Hand", "HEAD", (0.6, 0.12), alone=True, mirror=m)


def free_ends(m):
    drag("Arm", "HEAD", (0.12, 0.12), mirror=m)
    drag("Hand", "TAIL", (0.85, -0.1), mirror=m)


def free_broken(m):
    assert ops.armature.curve_sharp_corner(bone="Arm", end="HEAD") in (FIN, {'CANCELLED'})
    assert ops.armature.curve_sharp_corner(bone="Hand", end="TAIL") in (FIN, {'CANCELLED'})
    drag("Arm", "HEAD", (0.12, 0.12), mirror=m)
    drag("Hand", "TAIL", (0.85, -0.1), mirror=m)


def posed(m):
    turn("Hand", 0.7)
    turn("Arm", -0.3)


def posed_lined(m):
    lined(m)
    posed(m)


def flattened(m):
    lined(m)
    free_ends(m)
    assert ops.armature.curve_flatten(bone="Hand") == FIN


WAYS = (straight, lined, joint_broken, free_ends, free_broken, posed, posed_lined, flattened)


def flip(bone="Body", scale=(-1, 1), frame=BENT):
    doc.frame_current = frame
    named("Rig").bone_set(bone, scale=scale)


def bends(way, frame, mirror=False):
    doc.frame_current = frame
    way(mirror)


# --- The mirror image, its body flipped -------------------------------------------------------------------------------
for way in WAYS:
    for frame in (BENT, 0):
        if frame == 0 and "posed" in way.__name__:
            continue
        rig()
        bends(way, frame)
        plain = shows(BENT)
        flip()
        same(plain, shows(BENT), ("the body flipped", way.__name__, "on frame", frame), across)
        if frame == 0:
            rest = shows(0)
            for name in DRAWINGS:
                for p, q in zip(SHAPE, rest[name]):
                    assert math.dist(p, q) < 1e-4, ("on frame 0 nothing moves", way.__name__, name)

# --- Itself flipped: over its own line by its width, back along it by its length --------------------------------------
for scale, reflect in (((-1, 1), lambda p: (p[0], -p[1])), ((1, -1), across)):
    for way in (straight, lined, joint_broken, free_ends):
        rig()
        bends(way, BENT)
        plain = shows(BENT)
        flip("Arm", scale)
        same(plain, shows(BENT), ("the arm flipped", scale, way.__name__), reflect)

# --- Dragged while flipped: the mirror image of the same drags unflipped, and the same once unflipped again -----------
for way in WAYS:
    rig()
    bends(way, BENT)
    plain = shows(BENT)
    rig()
    flip()
    if way.__name__.startswith("posed"):
        # (Turned by its own angle, which runs the other way by itself.)
        way(True)
    else:
        bends(way, BENT, mirror=True)
    same(plain, shows(BENT), ("dragged while flipped", way.__name__), across)
    flip(scale=(1, 1))
    same(plain, shows(BENT), ("and unflipped again", way.__name__))

# --- Only the child at a joint flipped: its parent as it was, the joint smooth ----------------------------------------
rig()
bends(posed_lined, BENT)
plain = shows(BENT)
flip("Hand")
one = shows(BENT)
same(plain, one, "the parent keeps its curve", only=("Arm", "One"))
arm, hand = one["Arm"], one["Hand"]
into = math.atan2(arm[3][1] - arm[2][1], arm[3][0] - arm[2][0])
out = math.atan2(hand[1][1] - hand[0][1], hand[1][0] - hand[0][0])
assert abs(math.remainder(into - out, 2 * math.pi)) < 1e-3, ("the joint stays smooth", into, out)

# --- Flipped on frame 0 already: the drawing drawn there stays, and a pose moves it as before -------------------------
rig()
flip(frame=0)
rest = shows(0)
for name in DRAWINGS:
    for p, q in zip(SHAPE, rest[name]):
        assert math.dist(p, q) < 1e-4, ("flipped on frame 0", name, p, q)
later = shows(BENT)
same(rest, later, "flipped on frame 0, a later frame the same")

# --- Stretched, longer and thinner, nothing flips: as wide as its bone ----------------------------------------------------------------------
rig()
flip("Arm", (0.4, 1.5))
wide = shows(BENT)
for name in DRAWINGS:
    for p, q in zip(SHAPE, wide[name]):
        assert p[1] * q[1] > 0 and abs(q[1]) < abs(p[1]) + 1e-4, ("stretched, on the side of the bone it was", name, p, q)
        if name == "One":
            assert abs(0.4 * p[1] - q[1]) < 1e-4, ("as far from the bone as its width takes it", p, q)

print("ok")
