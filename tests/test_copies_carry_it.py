"""What a copy carries: layers and shapes copied on a frame an action bone moves them on, a draw order set in an action, a
reference made a layer of its own, a pinned foot's arc duplicated, pasted and mirrored, a path's control points mirrored.
And edits that leave the rest as it was: a path edit refused, a key added on a pinned foot's path, Apply Pose as Rest with
bones that aren't posed.

Run with:  OpenAnimate --background --python tests/test_copies_carry_it.py
"""

import math
import os
import tempfile
import traceback
import zipfile

import oanim

ops, layers, doc, wm = oanim.ops, oanim.data.layers, oanim.data.document, oanim.wm
FIN, NO = {"FINISHED"}, {"CANCELLED"}
path = os.path.join(tempfile.mkdtemp(prefix="oanim_copies_"), "scene.oanim")
failed = []


def section(test):
    try:
        ops.wm.read_homefile(confirmed="1")
        doc.frame_current = 0
        doc.auto_key = True
        doc.auto_freeze_keys = False
        test()
    except Exception:
        failed.append(test.__name__)
        traceback.print_exc()


def go(frame):
    doc.frame_current = frame


def named(name):
    return next(layer for layer in layers.all() if layer.name == name)


def bone(name, rig="rig"):
    return next(b for b in named(rig).bones if b["name"] == name)


def pick(name):
    for layer in layers.all():
        layer.selected = layer.name == name
    layers.active = named(name)


def add_bones(*bones):
    ops.layer.new_bone()
    layers.active.name = "rig"
    for name, head, tail, parent in bones:
        assert ops.armature.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]),
                                     tail_y=repr(tail[1]), parent=parent) == FIN
        ops.armature.select_none()


def square(name, x=0.0, y=0.0):
    ops.layer.new()
    layers.active.name = name
    layers.active.add_curve([(x, y), (x + 0.5, y), (x + 0.5, y + 0.5), (x, y + 0.5)], closed=True, fill=True)


def in_rig(name, x=0.0):
    layers.active = named("rig")
    square(name, x)
    if named(name).parent is None:
        ops.layer.move_to_group(group=str(named("rig").id))


def reopen():
    go(0)
    assert ops.wm.save_copy(filepath=path) == FIN
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN


def document():
    ops.wm.save_copy(filepath=path)
    with zipfile.ZipFile(path) as z:
        return z.read("document.json")


def near(a, b, off=1e-3):
    return len(a) == len(b) and all(abs(x - y) <= off for p, q in zip(a, b) for x, y in zip(p, q))


def action_bone_scene():
    """A dial whose action fades and lifts the drawing x, and bends its corner; the dial turned on frame 7."""
    add_bones(("dial", (4, 0), (5, 0), ""))
    in_rig("x")
    layers.active = named("rig")
    named("rig").select_bone("dial")
    assert ops.anim.action_new(name="dial", action_bone="1") == FIN
    go(10)
    named("rig").bone_set("dial", angle=1.0)
    named("x").opacity = 0.4
    named("x").location_y = 0.5
    named("x").set_point(0, (-0.5, -0.5))
    go(0)
    assert ops.anim.action_set(name="") == FIN
    go(7)
    named("rig").bone_set("dial", angle=1.0)
    reopen()


def layer_copied_where_an_action_bone_moves_it():
    def shown():
        out = []
        for frame in (0, 3, 7, 20):
            go(frame)
            x = named("x")
            out.append((x.opacity, x.location_y))
        return out

    for action in ("", "dial"):
        ops.wm.read_homefile(confirmed="1")
        action_bone_scene()
        want = shown()
        assert abs(want[2][0] - 0.4) < 1e-3, want
        if action:
            layers.active = named("rig")
            assert ops.anim.action_set(name=action) == FIN
        go(7)
        pick("rig")
        assert ops.layer.copy() == FIN
        if action:
            assert ops.anim.action_set(name="") == FIN
        ops.wm.read_homefile(confirmed="1")
        assert ops.layer.paste() == FIN
        assert near(shown(), want), (action, shown(), want)


def shapes_copied_where_an_action_bone_moves_them():
    action_bone_scene()

    def corner(point):
        out = []
        for frame in (0, 7):
            go(frame)
            out.append(named("x").shown()[0][point][:2])
        return out

    want = corner(0)
    assert want[1][0] < -0.3, want
    go(7)
    pick("x")
    ops.mesh.select_all()
    assert ops.mesh.copy() == FIN
    assert ops.mesh.paste(keyframes="1") == FIN
    assert near(corner(4), want), (corner(4), want)


def draw_order_of_an_action():
    add_bones(("arm", (4, 0), (5, 0), ""))
    in_rig("under")
    in_rig("top", 0.1)
    layers.active = named("rig")
    ops.armature.select_none()
    assert ops.anim.action_new(name="wave", action_bone="0") == FIN
    go(5)
    pick("under")
    assert ops.layer.draw_order_set(mode="FRONT", target="top") == FIN
    go(0)
    assert ops.anim.action_set(name="") == FIN

    def order(rig, name):
        layers.active = named(rig)
        assert ops.anim.action_set(name="wave") == FIN
        go(5)
        found = tuple(named(name).draw_order)
        go(0)
        assert ops.anim.action_set(name="") == FIN
        return found

    pick("rig")
    assert ops.layer.copy() == FIN
    assert ops.layer.paste() == FIN
    assert order("rig 1", "under 1") == ("FRONT", "top 1")
    assert order("rig", "under") == ("FRONT", "top")
    ops.wm.read_homefile(confirmed="1")
    for i in range(5):
        square("other%d" % i, i)
    assert ops.layer.paste() == FIN
    assert order("rig", "under") == ("FRONT", "top")


def reference_on_its_own():
    def scene():
        ops.wm.read_homefile(confirmed="1")
        square("ball")
        pick("ball")
        assert ops.layer.make_reference() == FIN
        layers.active.name = "ref"
        go(10)
        named("ball").rotation = 40.0
        named("ball").opacity = 0.5
        reopen()

    def shown(name):
        out = []
        for frame in (0, 5, 10):
            go(frame)
            out.append((named(name).rotation, named(name).opacity))
        return out

    def broken():
        pick("ref")
        return ops.layer.break_reference(), "ref"

    def original_gone():
        pick("ball")
        return ops.layer.delete(), "ref"

    def pasted():
        pick("ref")
        ops.layer.copy()
        done = ops.layer.paste()
        return done, layers.active.name

    for way in (broken, original_gone, pasted):
        for frame in (0, 10):
            scene()
            want = shown("ref")
            assert abs(want[1][0] - 20) < 0.01 and abs(want[2][1] - 0.5) < 1e-4, want
            go(frame)
            done, name = way()
            assert done == FIN
            assert near(shown(name), want), (way.__name__, frame, shown(name), want)


def leg(steps=True, pin="SCENE"):
    """A leg with an IK End at its ankle, and a step on 10 and 20 with an arc from a control point."""
    add_bones(("pelvis", (0, 0), (0, 0.4), ""), ("thigh_L", (0.3, 0), (0.42, -1), "pelvis"),
              ("calf_L", (0.42, -1), (0.3, -2), "thigh_L"), ("foot_L", (0.3, -2), (0.6, -2.05), "calf_L"))
    layers.active = named("rig")
    assert ops.armature.ik_base_add(bone="pelvis") == FIN
    assert ops.armature.ik_end_add(bone="foot_L") == FIN
    if pin:
        assert ops.armature.ik_pin_set(bone="foot_L", to=pin) == FIN
    ops.armature.select_none()
    reopen()
    layers.active = named("rig")
    doc.motion_paths = True
    if steps:
        for frame, x, y in ((10, 0.9, -1.2), (20, -0.4, -1.6)):
            go(frame)
            assert ops.armature.ik_drag(bone="foot_L", x=repr(x), y=repr(y)) == FIN
        reopen()
        layers.active = named("rig")
        doc.motion_paths = True


def foot():
    return {"layer": str(named("rig").id), "bone": "foot_L", "ik": "1"}


def arc():
    assert ops.anim.motion_path_control_add(frame="15", **foot()) == FIN
    assert ops.anim.motion_path_control_move(frame="20", index="0", x="0.3", y="-0.9", **foot()) == FIN


def ankle(frames, rig="rig", name="foot_L"):
    out = []
    for frame in frames:
        go(frame)
        out.append(named(rig).to_document(bone(name, rig)["head"]))
    return out


FRAMES = (10, 12, 15, 18, 20)


def a_pinned_foots_arc_goes_with_its_keys():
    def duplicated():
        return ops.anim.keys_duplicate(frames="40")

    def pasted():
        assert ops.anim.keys_copy() == FIN
        go(40)
        return ops.anim.keys_paste()

    for way in (duplicated, pasted):
        ops.wm.read_homefile(confirmed="1")
        leg()
        arc()
        want = ankle(FRAMES)
        assert want[2][1] > -1.2, want
        go(0)
        ops.armature.select_all()
        ops.anim.keys_select_all()
        assert way() == FIN
        # (Select All took frame 0's keys too: what was on 10 is on 50.)
        later = ankle([f + 40 for f in FRAMES])
        assert near(later, want, 0.01), (way.__name__, later, want)
        assert near(ankle(FRAMES), want, 0.01), (way.__name__, "the first step changed")


def a_pinned_foots_arc_mirrored():
    leg()
    arc()
    assert ops.anim.motion_path_handle(frame="10", side="OUT", x="0.7", y="0.6", **foot()) == FIN
    go(0)
    named("rig").name = "rig_L"
    pick("rig_L")
    assert ops.layer.symmetrize(animation="MIRROR") == FIN
    left, right = ankle(FRAMES, "rig_L"), ankle(FRAMES, "rig_R", "foot_R")
    assert near([(-x, y) for x, y in left], right, 0.01), (left, right)


def control_points_mirrored():
    square("hand_L", 1)
    doc.motion_paths = True
    for frame, x in ((10, 0.9), (20, -0.4)):
        go(frame)
        named("hand_L").location_x = x
        named("hand_L").location_y = -0.6
    go(0)
    hand = {"layer": str(named("hand_L").id)}
    assert ops.anim.motion_path_control_add(frame="15", **hand) == FIN
    assert ops.anim.motion_path_control_move(frame="20", index="0", x="0.8", y="0.3", **hand) == FIN
    pick("hand_L")
    assert ops.layer.symmetrize(animation="MIRROR") == FIN

    def at(name):
        out = []
        for frame in FRAMES:
            go(frame)
            out.append((named(name).location_x, named(name).location_y))
        return out

    left, right = at("hand_L"), at("hand_R")
    assert left[2][1] > -0.3, left
    assert near([(-x, y) for x, y in left], right, 0.01), (left, right)


def control_points_mirrored_in_an_action():
    add_bones(("dial_L", (-4, 0), (-5, 0), ""), ("dial_R", (4, 0), (5, 0), ""), ("a_L", (1, 0), (1.5, 0), ""),
              ("a_R", (-1, 0), (-1.5, 0), ""))
    layers.active = named("rig")
    named("rig").select_bone("dial_L")
    assert ops.anim.action_new(name="dial_L", action_bone="1") == FIN
    doc.motion_paths = True
    go(10)
    named("rig").bone_set("dial_L", angle=bone("dial_L")["angle"] + 1.0)
    named("rig").bone_set("a_L", position=(1.6, 0.6))
    go(20)
    named("rig").bone_set("a_L", position=(0.6, 1.0))
    go(0)
    here = {"layer": str(named("rig").id), "bone": "a_L"}
    assert ops.anim.motion_path_control_add(frame="15", **here) == FIN
    assert ops.anim.motion_path_control_move(frame="20", index="0", x="2.0", y="1.2", **here) == FIN
    left = ankle(FRAMES, name="a_L")
    straight = [((a[0] + b[0]) / 2, (a[1] + b[1]) / 2) for a, b in ((left[0], left[-1]),)][0]
    assert math.dist(left[2], straight) > 0.2, left
    go(0)
    assert ops.anim.action_set(name="") == FIN
    layers.active = named("rig")
    named("rig").select_bone("dial_L")
    assert ops.armature.symmetrize() == FIN
    layers.active = named("rig")
    assert ops.anim.action_set(name="dial_R") == FIN
    right = ankle(FRAMES, name="a_R")
    assert near([(-x, y) for x, y in left], right, 0.01), (left, right)


def a_refused_path_edit_changes_nothing():
    leg(pin="")
    go(15)
    before, step = document(), wm.undo_history()[1]
    assert ops.anim.motion_path_handle(frame="15", side="OUT", x="0.5", y="0.2", **foot()) == NO
    assert wm.undo_history()[1] == step and document() == before, "refused, but the path changed"


def a_key_on_a_pinned_path_leaves_the_foot():
    def turned(frame):
        go(frame)
        b = bone("foot_L")
        return math.atan2(b["tail"][1] - b["head"][1], b["tail"][0] - b["head"][0])

    for kind in ("KEYFRAME", "BREAKDOWN"):
        for frame in (5, 15):
            ops.wm.read_homefile(confirmed="1")
            leg()
            want = [turned(f) for f in (frame, 10, 20)]
            go(frame)
            assert ops.anim.motion_path_key_add(frame=str(frame), type=kind, **foot()) == FIN
            got = [turned(f) for f in (frame, 10, 20)]
            assert max(abs(a - b) for a, b in zip(got, want)) < 1e-3, (kind, frame, got, want)


def apply_pose_as_rest_with_bones_not_posed():
    for keep in ("1", "0"):
        ops.wm.read_homefile(confirmed="1")
        add_bones(("arm", (0, 0), (1, 0), ""), ("fore", (1, 0), (2, 0), "arm"), ("hand", (2, 0), (2.5, 0), "fore"))
        go(10)
        named("rig").bone_set("arm", angle=math.pi / 2)
        go(10)
        want = [bone("fore")["head"], bone("fore")["tail"], bone("hand")["tail"]]
        assert math.dist(want[1], (0, 2)) < 1e-3, want
        ops.armature.select_none()
        assert ops.armature.apply_pose_as_rest(keep_animation=keep) == FIN
        for frame in (0, 10) if keep == "1" else (0,):
            go(frame)
            got = [bone("fore")["head"], bone("fore")["tail"], bone("hand")["tail"]]
            assert near(got, want), (keep, frame, got, want)


for test in (layer_copied_where_an_action_bone_moves_it, shapes_copied_where_an_action_bone_moves_them, draw_order_of_an_action,
             reference_on_its_own, a_pinned_foots_arc_goes_with_its_keys, a_pinned_foots_arc_mirrored, control_points_mirrored,
             control_points_mirrored_in_an_action, a_refused_path_edit_changes_nothing,
             a_key_on_a_pinned_path_leaves_the_foot, apply_pose_as_rest_with_bones_not_posed):
    section(test)


def a_reference_keeps_the_blend_mode():
    square("ball")
    named("ball").blend_mode = "MULTIPLY"
    pick("ball")
    was = {l.id for l in layers.all()}
    assert ops.layer.make_reference() == FIN
    assert layers.active.id not in was and layers.active.blend_mode == "MULTIPLY", layers.active.blend_mode
    layers.active.name = "copy"
    pick("ball")
    assert ops.layer.group() == FIN
    layers.active.name = "holder"
    pick("holder")
    assert ops.layer.make_reference() == FIN
    copied = layers.active
    copied.name = "held"
    assert [c.blend_mode for c in copied.children] == ["MULTIPLY"]
    layers.active = copied
    assert ops.layer.break_reference() == FIN
    assert [c.blend_mode for c in layers.active.children] == ["MULTIPLY"]


section(a_reference_keeps_the_blend_mode)
assert not failed, failed
print("test_copies_carry_it: ok")
