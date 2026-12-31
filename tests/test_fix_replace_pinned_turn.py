"""Auto-Freeze Keys on a pinned arm in a Replace fix being edited: the arm turned between two poses, the poses beside it stay and so does its
hand on the frame turned, where the fix goes its own way between the hand's keys.

Run with:  OpenAnimate --background --python tests/test_fix_replace_pinned_turn.py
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
    """An arm pinned with Keep Angle, its hand in its bone layer or in one of its `own`; a knob's main action turning upper arm,
    forearm and hand by `main` halfway and less at its end; and a fix along that, open. Returns the hand's bone layer."""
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
    for frame, share in ((12, 1), (24, .3)):
        doc.frame_current = frame
        for layer, name, by in zip(("Body", "Body", home), ("Upper", "Lower", "Hand"), main):
            turned(layer, name, by * share)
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
    assert doc.action == fix["name"]
    if fix["blend"] != blend:
        assert A.bone_fix_set(name=fix["name"], blend=blend) == FIN
    doc.frame_current = 25
    named("Body").bone_set("Dial", knob=(24, 0))
    turned("Body", "Upper", .2)
    turned("Body", "Lower", -.25)
    turned(home, "Hand", .15)
    return home


def film(home, frames):
    out = {}
    for frame in frames:
        doc.frame_current = frame
        out[frame] = [tuple(named(l).to_document(bone(l, b)["tail"])) for l, b in (("Body", "Upper"), ("Body", "Lower"), (home, "Hand"))]
    return out


def pick(home):
    for layer in {home, "Body"}:
        layers.active = named(layer)
        A.select_none()
    layers.active = named("Body")
    named("Body").select_bone("Lower")


for blend in ("ADD", "REPLACE"):
    for own in (False, True):
        for main in ((.4, -.3, .5), (-.3, .4, -.4)):
            for frame in (7, 10, 16):
                home = scene(own, blend, main)
                doc.auto_freeze_keys = True
                for at, by in ((13, .2), (19, -.15)):
                    doc.frame_current = at
                    turned("Body", "Hips", by)
                frames = (frame, 13, 19, 25)
                was = film(home, frames)
                pick(home)
                doc.frame_current = frame
                assert A.rotate(angle=".001") == FIN
                now = film(home, frames)
                for f in was:
                    off = max(math.dist(p, q) for p, q in zip(was[f], now[f]))
                    assert off < 2e-3, (blend, own, main, frame, f, off)
print("ok")
