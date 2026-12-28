"""Points that ease with Smooth keys on the original and on its live copy, the copy broken or pushed: no one Smooth through the keys of both
shows what the two did, so it is keyed on more frames, as few as hold it within half a pixel, and how many is said when it is more than
a few. With each point keyed for itself and with Key Whole Drawing, on the main timeline and in an action.

Run with:  OpenAnimate --background --python tests/test_reference_smooth_both.py
"""
import math
import random
import re

import oanim

ops, layers, doc, wm = oanim.ops, oanim.data.layers, oanim.data.document, oanim.wm
DONE = {"FINISHED"}
END = 40
PIXEL = 2 / 1080


def by_id(which):
    return next(layer for layer in layers.all() if layer.id == which)


def only(which):
    for layer in layers.all():
        layer.selected = layer.id == which
    layers.active = by_id(which)


def shape(which):
    points, curves = by_id(which).shown()
    return [tuple(p[:2]) for p in points] + [tuple(h) for curve, _ in curves for c in curve for h in c[1:3]]


def film(which):
    shown = []
    for frame in range(END + 1):
        doc.frame_current = frame
        shown.append(shape(which))
    doc.frame_current = 0
    return shown


def off(a, b):
    return max(math.dist(p, q) for one, other in zip(a, b, strict=True) for p, q in zip(one, other, strict=True)) / PIXEL


def action(rig, name):
    if rig:
        doc.frame_current = 0
        only(rig)
        assert ops.anim.action_set(name=name) == DONE


def run(seed, whole, in_action, how, far=.25):
    rnd = random.Random(seed)
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current, doc.auto_key, doc.frame_end = 0, True, END
    ops.anim.keys_deselect_all()
    ops.anim.keys_interpolation_set(interp="SMOOTH", hold="0", interval="1")
    rig = 0
    if in_action:
        ops.layer.new_bone()
        rig = layers.active.id
        assert ops.armature.bone_add(name="low", head_x="0", head_y="0", tail_x="0", tail_y=".5", parent="") == DONE
    ops.layer.new()
    art = layers.active.id
    layers.active.add_curve([(-.4, -.4), (.4, -.4), (.3, .4), (-.3, .3)], closed=True, fill=True)
    if rig and by_id(art).parent is None:
        only(art)
        assert ops.layer.move_to_group(group=str(rig)) == DONE
    if not whole:
        assert ops.anim.key_whole_drawing_set(layer=str(art), on="0") == DONE
    only(art)
    assert ops.layer.make_reference() == DONE
    copy = layers.active.id
    assert ops.layer.reference_set(edit_points="1") == DONE
    if rig:
        only(rig)
        assert ops.anim.action_new(name="Wave") == DONE

    def move(which, frames):
        for frame in frames:
            doc.frame_current = frame
            for i in rnd.sample(range(4), 2):
                x, y = shape(which)[i]
                by_id(which).set_point(i, (x + rnd.uniform(-far, far), y + rnd.uniform(-far, far)))
        doc.frame_current = 0

    move(art, sorted(rnd.sample(range(3, END), 3)))
    move(copy, sorted(rnd.sample(range(3, END), 3)))
    was = film(copy)
    keyed = set(by_id(art).key_frames) | set(by_id(copy).key_frames)
    if in_action == "put away":
        action(rig, "")
    only(copy)
    serial = wm.banner_report()[0]
    if how == "break":
        assert ops.layer.break_reference() == DONE
    else:
        assert ops.layer.reference_apply(kind="ALL") == DONE
    said = wm.banner_report()
    said = said[3] if said[0] != serial else ""
    if in_action == "put away":
        action(rig, "Wave")
    changed = copy if how == "break" else art
    more = len(set(by_id(changed).key_frames) - keyed)
    return off(was, film(copy)), more, len(keyed), said


for whole in (True, False):
    for in_action in ("", "open", "put away"):
        for how in ("break", "push"):
            for seed in range(3):
                what = (whole, in_action, how, seed)
                far, more, keyed, said = run(seed, whole, in_action, how)
                assert far < .55, (what, far, said)
                assert "check the other frames" not in said, (what, said)
                # (Every frame keyed would hold it as well.)
                assert more < (END - keyed) * .8, (what, more, keyed)
                counted = re.search(r"got keys on (\d+) more frames", said)
                assert (int(counted[1]) if counted else 0) == (more if more > 3 else 0), (what, more, said)

# --- Moved so little that one Smooth is near enough: no key more, and not a word ---
for whole in (True, False):
    far, more, keyed, said = run(1, whole, "", "break", far=.0008)
    assert far < .55 and more == 0 and "more frames" not in said, (whole, far, more, said)
print("test_reference_smooth_both: ok")
