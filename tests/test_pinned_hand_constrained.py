"""A hand with constraints, in a bone layer of its own, on an arm pinned with Keep Angle shows as one in the arm's own bone layer does: a
limit is one from how the arm is now, and an edit of the arm by a hair moves nothing.

Run with:  OpenAnimate --background --python tests/test_pinned_hand_constrained.py
"""
import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
A = ops.armature
FIN = {"FINISHED"}


def named(name):
    return next(l for l in layers.all() if l.name == name)


def bone(layer, name):
    return next(b for b in named(layer).bones if b["name"] == name)


def add(layer, name, head, tail, parent="", hung=""):
    layers.active = named(layer)
    assert A.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]), tail_y=repr(tail[1]),
                      parent=parent) == FIN
    A.select_none()
    if hung:
        assert A.bone_parent_set(bone=name, parent=hung, parent_layer=str(named("Body").id)) == FIN


def scene(own, hand_turn, settle):
    """Hips turned on 5 and 12 under an arm pinned to the scene with Keep Angle; its hand in the arm's bone layer, or in one of its
    `own`. Returns the hand's bone layer."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.frame_end = 20
    doc.auto_key = doc.auto_freeze_keys = True
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Body"
    add("Body", "hips", (0, 0), (0, .8))
    add("Body", "upper", (.2, .9), (.9, .6), "hips")
    add("Body", "lower", (.9, .6), (1.4, 1), "upper")
    home = "Hand" if own else "Body"
    if own:
        assert ops.layer.new_bone() == FIN
        layers.active.name = "Hand"
        if layers.active.parent is None:
            assert ops.layer.move_to_group(group=str(named("Body").id)) == FIN
    add(home, "hand", (1.4, 1), (1.9, 1), "" if own else "lower", "lower" if own else "")
    settle(home)
    layers.active = named("Body")
    A.select_none()
    assert A.ik_base_add(bone="upper") == FIN
    A.select_none()
    assert A.ik_end_add(bone="lower") == FIN
    assert A.ik_pin_set(bone="lower", type="IK_END", to="SCENE") == FIN
    for frame, turn in ((5, .3), (12, -.3)):
        doc.frame_current = frame
        named("Body").bone_set("hips", angle=bone("Body", "hips")["setup_angle"] + turn)
        if hand_turn:
            named(home).bone_set("hand", angle=bone(home, "hand")["setup_angle"] + hand_turn)
    return home


def film(home, frames=(5, 8, 12)):
    out = {}
    for frame in frames:
        doc.frame_current = frame
        out[frame] = [tuple(named(l).to_document(bone(l, b)["tail"])) for l, b in (("Body", "lower"), (home, "hand"))]
    return out


def off(a, b):
    return max(math.dist(p, q) for frame in a for p, q in zip(a[frame], b[frame]))


def by_a_hair(home, frame, how):
    """The lower arm edited by next to nothing (or keyed) on `frame`: how far anything goes there and
    on the frames keyed."""
    frames = sorted({5, 12, frame})
    was = film(home, frames)
    if home != "Body":
        layers.active = named(home)
        A.select_none()
    layers.active = named("Body")
    A.select_none()
    named("Body").select_bone("lower")
    doc.frame_current = frame
    assert {"TURN": lambda: A.rotate(angle=".001"),
            "MOVE": lambda: A.translate(move_x=".00001", move_y="0"),
            "KEY": lambda: ops.anim.keyframe_insert()}[how]() == FIN
    return off(was, film(home, frames))


SETTINGS = {
    "none": None,
    "limit": ("LIMIT_ANGLE", {"min_angle": -math.pi / 6, "max_angle": math.pi / 6}),
    "limit, half": ("LIMIT_ANGLE", {"min_angle": -math.pi / 9, "max_angle": math.pi / 9, "influence": .5}),
    "copy, half": ("COPY_ROTATION", {"influence": .5}),
    "independent, half": ("INDEPENDENT_ANGLE", {"influence": .5}),
    "independent": ("INDEPENDENT_ANGLE", {}),
    "look": ("LOOK_AT", {}),
    "look, half": ("LOOK_AT", {"influence": .5}),
}


def with_constraint(setting):
    def settle(home):
        add(home, "aim", (2.5, 2), (2.8, 2.2))
        if setting:
            kind, values = setting
            layers.active = named(home)
            named(home).select_bone("hand")
            layers.active = named(home)
            assert A.constraint_add(type=kind) == FIN
            if kind in ("COPY_ROTATION", "LOOK_AT"):
                named(home).bone_constraint_set("hand", 0, target="aim")
            if values:
                named(home).bone_constraint_set("hand", 0, **values)
    return settle


for name, setting in SETTINGS.items():
    for hand_turn in (0, .4, -.7):
        together = film(scene(False, hand_turn, with_constraint(setting)))
        apart = film(scene(True, hand_turn, with_constraint(setting)))
        assert off(together, apart) < 2e-3, (name, hand_turn, off(together, apart), together, apart)
        for frame, how in ((5, "TURN"), (8, "TURN"), (12, "MOVE"), (8, "KEY")):
            for own in (False, True):
                moved = by_a_hair(scene(own, hand_turn, with_constraint(setting)), frame, how)
                assert moved < 2e-3, (name, hand_turn, own, frame, how, moved)
print("ok")
