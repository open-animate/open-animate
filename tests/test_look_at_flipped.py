"""Look At under a flipped head: an eye's pupil and a controller's knob look at the target, up and down and to the
side, as the mirror image of the head unflipped. Flipped by a pose, on frame 0, by its width or its length, and
turned as well.

Run with:  OpenAnimate --background --python tests/test_look_at_flipped.py
"""

import math

import oanim

ops, doc, layers, wm = oanim.ops, oanim.data.document, oanim.data.layers, oanim.wm
FIN = {'FINISHED'}


def named(name):
    return next(l for l in layers.all() if l.name == name)


def bone(name, layer="Rig"):
    return next(b for b in named(layer).bones if b["name"] == name)


def look(frame):
    """Go to `frame`, everything there worked out again."""
    doc.frame_current = frame + 1
    doc.frame_current = frame


def add(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]),
                                 tail_y=repr(tail[1]), parent=parent) == FIN
    ops.armature.select_none()


def pick(*names, layer="Rig"):
    layers.active = named(layer)
    ops.armature.select_none()
    for name in names:
        named(layer).select_bone(name, extend=True)


def new_rig(name="Rig"):
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = name


def rig():
    """A body, an arm on it and a hand connected to the arm."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0
    new_rig()
    add("Body", (0, -1), (0, -0.5))
    add("Arm", (0, 0), (0.8, 0.2), "Body")
    add("Hand", (0.8, 0.2), (1.2, 0.6), "Arm")
    assert ops.armature.bone_relations_set(bone="Hand", connected="1") == FIN


def mirrored(p):
    return -p[0], p[1]


RING = [(0.5 + 0.3 * math.cos(i * math.pi / 6), 0.3 + 0.2 * math.sin(i * math.pi / 6)) for i in range(12)]


def looked(side, flipped_on, kind, turn, target, along=False):
    """Where the pupil (or knob, "riding" the head while its box doesn't) is on frame 12, the head flipped for `side`
    -1, turned by `turn`, the target at `target`."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0
    new_rig()
    rest = side if flipped_on == 0 else 1  # all the setup mirrored, made on a head flipped already
    add("Head", (0, -0.5), (0, 0))
    # Flipped along its length it points the other way, so half a turn more has it stand as the mirror image does.
    scale = (1, side) if along else (side, 1)
    stand = math.pi / 2 + (math.pi if along and side < 0 else 0)
    if flipped_on == 0:
        named("Rig").bone_set("Head", scale=scale, angle=stand)
    add("Case", (0, -2), (0, -1.5))
    add("Pupil", (rest * 0.5, 0.3), (rest * 0.55, 0.3), "Case" if kind == "riding" else "Head")
    add("Mark", (rest * 2, 1), (rest * 2.2, 1))
    ops.layer.new()
    layers.active.name = "White"
    layers.active.add_curve([(rest * x, y) for x, y in RING], closed=True, fill=True)
    assert ops.layer.move_to_group(group=str(named("Rig").id)) == FIN
    layers.active = named("White")
    assert ops.layer.parent_bone_set(bone="Head") == FIN
    pick("Pupil")
    settings = {"target": "Mark", **({"shape_layer": "White"} if kind != "box" else {})}
    if kind != "pupil":
        assert ops.armature.bone_convert(type="CONTROLLER_2D") == FIN
        for way in ("LEFT", "RIGHT", "UP", "DOWN"):
            pick("Pupil")
            assert ops.armature.controller_action_new(side=way) == FIN
            doc.frame_current = 5
            ops.anim.action_set(name="")
            doc.frame_current = 0
    if kind == "riding":
        assert ops.armature.bone_relations_set(bone="Pupil", knob_independent="1") == FIN
        assert ops.armature.bone_relations_set(bone="Pupil", knob_parent="Head") == FIN
        named("Rig").bone_set("Pupil", contain_knob=False)
    assert ops.armature.constraint_add(bone="Pupil", type="LOOK_AT") == FIN
    named("Rig").bone_constraint_set("Pupil", 0, **settings)
    doc.frame_current = flipped_on or 12
    if flipped_on:
        named("Rig").bone_set("Head", scale=scale)
    named("Rig").bone_set("Head", angle=stand + turn * side)
    named("Rig").bone_set("Mark", position=(side * target[0], target[1]))
    look(12)
    b = bone("Pupil")
    return b["head"] if kind == "pupil" else b["knob_head"]


for kind in ("pupil", "knob", "box", "riding"):
    for flipped_on, along in ((12, False), (0, False), (12, True), (0, True)):
        for turn in (0.0, 0.6):
            for target in ((-3, 2), (2, 3), (4, -2)):
                plain = looked(1, flipped_on, kind, turn, target)
                flipped = looked(-1, flipped_on, kind, turn, target, along)
                what = (kind, "flipped on", flipped_on, "along" if along else "across", turn, target)
                assert math.dist(mirrored(plain), flipped) < 2e-3, (what, mirrored(plain), flipped)

print("OK: Look At under a flipped head is the mirror image")
