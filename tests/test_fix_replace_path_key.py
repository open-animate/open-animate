"""In a Replace fix being edited, a key put on a bone's path where it is, or for another path's timing pasted onto it, keeps the bone where it
shows: between its keys that is more than those give.

Run with:  OpenAnimate --background --python tests/test_fix_replace_path_key.py
"""
import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
A, M = ops.armature, ops.anim
FIN = {"FINISHED"}


def body():
    return next(l for l in layers.all() if l.name == "Body")


def bone(name):
    return next(b for b in body().bones if b["name"] == name)


def pick(name):
    layers.active = body()
    A.select_none()
    body().select_bone(name)


def place(name, at, turn):
    body().bone_set(name, position=at, angle=bone(name)["setup_angle"] + turn)


def shown(frame):
    doc.frame_current = frame
    return tuple(bone("Free")["head"]) + tuple(bone("Free")["tail"])


def scene(blend):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.frame_end = 40
    doc.auto_key, doc.auto_freeze_keys = True, False
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Body"
    for name, head, tail in (("Dial", (3, 3), (3.5, 3)), ("Free", (-1, 0), (-.6, .2)), ("Other", (1, 0), (1.4, .2))):
        A.select_none()
        assert A.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]), tail_y=repr(tail[1])) == FIN
    assert M.action_new(name="Dial Right") == FIN
    for frame, share in ((8, 1), (18, -.7), (24, .2)):
        doc.frame_current = frame
        place("Free", (-1 + .5 * share, .4 * share), .8 * share)
    M.action_set(name="")
    doc.frame_current = 0
    pick("Dial")
    assert A.bone_convert(type="CONTROLLER_2D") == FIN
    assert A.controller_side(side="RIGHT", action="Dial Right") == FIN
    doc.frame_current = 5
    body().bone_set("Dial", knob=(0, 0))
    pick("Dial")
    assert A.bone_fix_new() == FIN
    fix = body().bone_fixes[0]
    if fix["blend"] != blend:
        assert A.bone_fix_set(name=fix["name"], blend=blend) == FIN
    doc.frame_current = 25
    body().bone_set("Dial", knob=(24, 0))
    place("Free", (-.7, .5), .4)
    place("Other", (1.3, .5), 0)
    doc.frame_current = 8
    place("Other", (1, .4), 0)
    doc.frame_current = 3


for blend in ("ADD", "REPLACE"):
    for on in (3, 8):
        scene(blend)
        was = shown(8)
        doc.frame_current = on
        pick("Free")
        assert M.motion_path_key_add(frame="8") == FIN
        assert M.motion_path_key_add(frame="8") == {"CANCELLED"}
        assert math.dist(was, shown(8)) < 1e-4, ("a key where it is", blend, on, was, shown(8))
        doc.frame_current = 3
        assert math.dist(was, shown(8)) < 1e-4, ("a key where it is, gone back to", blend, on, was, shown(8))
    scene(blend)
    was = shown(8)
    layer = str(body().id)
    assert M.motion_path_copy(layer=layer, bone="Other") == FIN
    assert M.motion_path_paste(layer=layer, bone="Free", how="TIMING") == FIN
    assert M.motion_path_key_add(layer=layer, bone="Free", head="1", frame="8") == {"CANCELLED"}
    doc.frame_current = 3
    assert math.dist(was, shown(8)) < 1e-4, ("another path's timing", blend, was, shown(8))
print("ok")
