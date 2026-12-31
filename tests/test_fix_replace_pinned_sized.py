"""Auto-Freeze Keys on a pinned arm in a Replace fix being edited: the forearm sized between two poses stays as it is shown once the frame
is left and gone back to.

Run with:  OpenAnimate --background --python tests/test_fix_replace_pinned_sized.py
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
    A.select_none()
    assert A.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]), tail_y=repr(tail[1]),
                      parent=parent) == FIN
    A.select_none()
    if hung:
        assert A.bone_parent_set(bone=name, parent=hung, parent_layer=str(named("Body").id)) == FIN


def turned(layer, name, by):
    named(layer).bone_set(name, angle=bone(layer, name)["setup_angle"] + by)


def scene(own, blend, main):
    """An arm pinned with Keep Angle, its hand in its bone layer or in one of its `own`; a knob's main action turning upper arm and forearm by
    `main` and sizing the forearm; and a fix along that, open, the arm posed on 17, the hips and hand on 25 too."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.frame_end = 40
    doc.auto_key, doc.auto_freeze_keys = True, False
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Body"
    add("Body", "Dial", (3, 3), (3.5, 3))
    add("Body", "Hips", (0, 0), (0, .6))
    add("Body", "Upper", (.1, .6), (.6, .9), "Hips")
    add("Body", "Lower", (.6, .9), (1.1, .6), "Upper")
    home = "Body"
    if own:
        home = "Hand"
        assert ops.layer.new_bone() == FIN
        layers.active.name = home
        if layers.active.parent is None:
            assert ops.layer.move_to_group(group=str(named("Body").id)) == FIN
    add(home, "Hand", (1.1, .6), (1.4, .6), "" if own else "Lower", "Lower" if own else "")
    layers.active = named("Body")
    A.select_none()
    assert A.ik_base_add(bone="Upper") == FIN
    A.select_none()
    assert A.ik_end_add(bone="Lower") == FIN
    assert A.ik_pin_set(bone="Lower", type="IK_END", to="SCENE") == FIN
    assert ops.anim.action_new(name="Dial Right") == FIN
    doc.frame_current = 4
    turned("Body", "Upper", main[0])
    turned("Body", "Lower", main[1])
    named("Body").bone_set("Lower", scale=(1.15, 1.15))
    doc.frame_current = 18
    turned("Body", "Upper", -main[0] / 2)
    turned("Body", "Lower", main[1] / 10)
    ops.anim.action_set(name="")
    doc.frame_current = 0
    A.select_none()
    layers.active = named("Body")
    named("Body").select_bone("Dial")
    assert A.bone_convert(type="CONTROLLER_2D") == FIN
    assert A.controller_side(side="RIGHT", action="Dial Right") == FIN
    doc.frame_current = 5
    named("Body").bone_set("Dial", knob=(0, 0))
    named("Body").select_bone("Dial")
    assert A.bone_fix_new() == FIN
    fix = named("Body").bone_fixes[0]
    if fix["blend"] != blend:
        assert A.bone_fix_set(name=fix["name"], blend=blend) == FIN
    doc.frame_current = 25
    named("Body").bone_set("Dial", knob=(24, 0))
    for frame, layer, name, by in ((17, "Body", "Upper", .2), (17, "Body", "Lower", -.4), (25, "Body", "Hips", -.175), (17, home, "Hand", .3),
                                   (25, home, "Hand", -.2)):
        doc.frame_current = frame
        turned(layer, name, by)
    return home


def now(home):
    return [tuple(named(l).to_document(bone(l, b)["tail"])) for l, b in (("Body", "Upper"), ("Body", "Lower"), (home, "Hand"))]


def turn():
    return bone("Body", "Lower")["angle"] - bone("Body", "Lower")["setup_angle"]


for blend in ("ADD", "REPLACE"):
    for own in (False, True):
        for main in ((.89, .467), (-.6, .5)):
            for frame in (4, 7, 12):
                home = scene(own, blend, main)
                doc.auto_freeze_keys = True
                doc.frame_current = frame
                for layer in {home, "Body"}:
                    layers.active = named(layer)
                    A.select_none()
                layers.active = named("Body")
                named("Body").select_bone("Lower")
                assert A.resize(scale=".7") == FIN
                shows, turns = now(home), turn()
                doc.frame_current = frame + 1
                doc.frame_current = frame
                off = max(math.dist(p, q) for p, q in zip(shows, now(home)))
                assert off < 2e-3 and abs(turn() - turns) < 2e-3, (blend, own, main, frame, off, turns, turn())
print("ok")
