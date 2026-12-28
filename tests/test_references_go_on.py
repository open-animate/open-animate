"""References broken, copied or mirrored go on moving as they showed (their original's bone, its frame-by-frame drawings), a
mirrored one never shows itself; and what is copied of a rig is what it shows: bones copied with an action open, a pinned
foot's pose, its arc pasted into another character. Edits that keep the rest: Apply Pose as Rest under an Independent
Angle, a path's dot moved and a key added, weights taken off where there are none.

Run with:  OpenAnimate --background --python tests/test_references_go_on.py
"""

import json
import math
import os
import tempfile
import traceback
import zipfile

import _oanim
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


def main():
    go(0)
    ops.anim.action_set(name="")


def enter(name):
    go(0)
    layers.active = named("rig")
    assert ops.anim.action_set(name=name, layer=str(named("rig").id)) == FIN


def corner(name, frames=(0, 5, 10)):
    out = []
    for frame in frames:
        go(frame)
        out.append(tuple(named(name).shown()[0][0][:2]))
    go(0)
    return out


def angles(name, frames=(0, 5, 10, 20)):
    out = []
    for frame in frames:
        go(frame)
        out.append((bone(name)["angle"],))
    go(0)
    return out


def turned_to(name, frame, angle):
    go(frame)
    named("rig").bone_set(name, angle=angle)


def leg():
    """A leg pinned at its foot, hanging from a pelvis held at its base."""
    add_bones(("pelvis", (0, 0), (0, 0.4), ""), ("thigh_L", (0.3, 0), (0.7, -0.9), "pelvis"),
              ("calf_L", (0.7, -0.9), (0.3, -1.8), "thigh_L"), ("foot_L", (0.3, -1.8), (0.6, -1.85), "calf_L"),
              ("tgt", (3, -1), (3.5, -1), ""))
    assert ops.armature.ik_base_add(bone="pelvis") == FIN
    assert ops.armature.ik_end_add(bone="foot_L") == FIN
    assert ops.armature.ik_pin_set(bone="foot_L", to="SCENE") == FIN
    ops.armature.select_none()
    reopen()
    layers.active = named("rig")


def foot_to(frame, x, y):
    go(frame)
    assert ops.armature.ik_drag(bone="foot_L", x=str(x), y=str(y)) == FIN


def ends(names=("thigh_L", "calf_L", "foot_L"), rig="rig"):
    return [bone(name, rig)[end] for name in names for end in ("head", "tail")]


def three_ways(scene, frames):
    """A reference of "ball" shows the same broken, its original deleted, and pasted alone; on frame 0 and off it."""
    for how in ("break", "delete", "paste"):
        for at in (0, 10):
            ops.wm.read_homefile(confirmed="1")
            scene()
            pick("ball")
            assert ops.layer.make_reference() == FIN
            layers.active.name = "ref"
            reopen()
            want = corner("ref", frames)
            assert math.dist(want[0], want[-1]) > 0.3, want
            go(at)
            pick("ball" if how == "delete" else "ref")
            if how == "break":
                assert ops.layer.break_reference() == FIN
            elif how == "delete":
                assert ops.layer.delete() == FIN
            else:
                assert ops.layer.copy() == FIN
                go(0)
                assert ops.layer.paste() == FIN
                layers.active.name = "pasted"
                named("ref").name = "was"
                named("pasted").name = "ref"
            assert near(corner("ref", frames), want), (how, at, corner("ref", frames), want)
            reopen()
            assert near(corner("ref", frames), want), (how, at, "reopened")


def a_reference_follows_its_originals_bone():
    def scene(deform, group):
        add_bones(("a", (0, 0), (0, 1), ""), ("b", (0, 1), (0, 2), "a"))
        in_rig("ball", 0.5)
        if group:
            layers.active = named("rig")
            ops.layer.new_group()
            layers.active.name = "held"
            if named("held").parent is None:
                ops.layer.move_to_group(group=str(named("rig").id))
            pick("ball")
            ops.layer.move_to_group(group=str(named("held").id))
        layers.active = named("held" if group else "ball")
        assert ops.layer.parent_bone_set(bone="b", deform=deform) == FIN
        turned_to("a", 10, 0.8)
        go(0)

    for deform, group in (("LAYER", False), ("POINTS", False), ("LAYER", True), ("POINTS", True)):
        three_ways(lambda: scene(deform, group), (0, 5, 10))


def a_reference_changes_drawings_with_its_original():
    def scene():
        square("ball")
        assert ops.layer.convert_to_fbf(layer="ball") == FIN
        for frame, x in ((5, -1), (10, -2)):
            go(frame)
            assert ops.fbf.drawing_new(layer="ball", mode="DUPLICATE") == FIN
            named("ball").set_point(0, (x, 1))
        go(0)

    three_ways(scene, (0, 3, 5, 10, 14))


def a_reference_with_follow_animation_off_stays_still():
    add_bones(("a", (0, 0), (0, 1), ""))
    in_rig("ball")
    layers.active = named("rig")
    assert ops.anim.action_new(name="wave") == FIN
    go(10)
    named("ball").set_point(0, (-1, 0))
    main()
    pick("ball")
    assert ops.layer.make_reference() == FIN
    layers.active.name = "ref"
    assert ops.layer.reference_set(follow_animation="0") == FIN
    reopen()
    pick("ref")
    assert ops.layer.break_reference() == FIN
    enter("wave")
    now = corner("ref")
    assert near(now, [now[0]] * 3), now
    assert math.dist(corner("ball")[2], corner("ball")[0]) > 0.5


def symmetrized_in_a_reference_of_a_pair():
    ops.layer.new_group()
    layers.active.name = "g"
    for name, x in (("hand_L", 1), ("hand_R", -1.4)):
        square(name, x)
        pick(name)
        if named(name).parent is None or named(name).parent.name != "g":
            ops.layer.move_to_group(group=str(named("g").id))
    pick("g")
    assert ops.layer.make_reference() == FIN
    layers.active.name = "r"
    reopen()
    inside = {layer.name: layer.id for layer in named("r").children}
    for layer in layers.all():
        layer.selected = layer.id == inside["hand_L"]
    layers.active = next(layer for layer in named("r").children if layer.name == "hand_L")
    assert ops.layer.symmetrize() == FIN
    original = next(layer.id for layer in named("g").children if layer.name == "hand_R")
    right = next(layer for layer in named("r").children if layer.name == "hand_R")
    assert _oanim.layer_reference_source(right.id) == original, _oanim.layer_reference_source(right.id)
    reopen()
    right = next(layer for layer in named("r").children if layer.name == "hand_R")
    assert len(right.shown()[0]) == 4, "it was lost"


def a_reference_mirrored_keeps_moving():
    square("ball", 1)
    go(10)
    ball = named("ball")
    ball.rotation, ball.opacity, ball.location_y = 40, 0.5, 0.6
    go(0)
    pick("ball")
    assert ops.layer.make_reference() == FIN
    layers.active.name = "ref_L"
    reopen()
    pick("ref_L")
    assert ops.layer.symmetrize(animation="MIRROR") == FIN
    for frame in (0, 5, 10):
        go(frame)
        left, right = named("ref_L"), named("ref_R")
        assert near([(right.rotation, right.opacity, right.location_y)], [(-left.rotation, left.opacity, left.location_y)]), \
            (frame, right.rotation, right.opacity)
        assert frame == 0 or abs(right.rotation) > 10


def bones_copied_with_an_action_open():
    for copied, pasted in (("", ""), ("wave", ""), ("wave", "wave")):
        ops.wm.read_homefile(confirmed="1")
        add_bones(("arm", (0, 0), (1, 0), ""))
        turned_to("arm", 10, 0.5)
        turned_to("arm", 20, -0.5)
        go(0)
        layers.active = named("rig")
        ops.armature.select_none()
        assert ops.anim.action_new(name="wave") == FIN
        turned_to("arm", 10, 2.0)
        main()
        reopen()
        layers.active = named("rig")
        if copied:
            enter(copied)
        named("rig").select_bone("arm")
        assert ops.armature.copy() == FIN
        main()
        if pasted:
            enter(pasted)
        layers.active = named("rig")
        assert ops.armature.paste(keyframes="1", actions="0") == FIN
        assert doc.action == pasted
        main()
        assert near(angles("arm.001"), angles("arm")) and abs(angles("arm")[2][0] - 0.5) < 1e-3, (copied, pasted, "main")
        enter("wave")
        assert near(angles("arm.001"), angles("arm")) and abs(angles("arm")[2][0] - 2) < 1e-3, (copied, pasted, "wave")


def a_pinned_foots_pose_copied_between_keys():
    leg()
    foot_to(10, 1.2, -1)
    foot_to(20, -0.8, -1)
    go(0)
    reopen()
    layers.active = named("rig")
    go(15)
    for i, name in enumerate(("thigh_L", "calf_L", "foot_L")):
        named("rig").select_bone(name, extend=i > 0)
    want = ends()
    assert ops.pose.copy() == FIN
    for how in ("KEYS", "LOOK", "PLACE"):
        go(40)
        ops.pose.paste(paste_as=how)
        assert near(ends(), want, 2e-3), (how, ends(), want)


def a_pinned_foots_arc_pasted_into_another_character():
    leg()
    pick("rig")
    assert ops.layer.duplicate() == FIN
    layers.active.name = "walker"
    layers.active = named("rig")
    doc.motion_paths = True
    foot_to(10, 0.9, -1.6)
    foot_to(20, -0.4, -1.6)
    go(0)
    on = dict(layer=str(named("rig").id), bone="foot_L", ik="1")
    named("rig").select_bone("foot_L")
    assert ops.anim.motion_path_handle(frame="10", side="OUT", x="0", y="0.8", **on) == FIN
    assert ops.anim.motion_path_handle(frame="20", side="IN", x="0", y="0.8", **on) == FIN

    def ankle(rig):
        out = []
        for frame in (10, 12, 15, 18, 20):
            go(frame)
            out.append(bone("foot_L", rig)["head"])
        go(0)
        return out

    want = ankle("rig")
    assert want[2][1] > -0.8, want
    pick("rig")
    ops.armature.select_all()
    ops.anim.keys_select(frame_start="10", frame_end="20")
    assert ops.anim.keys_copy() == FIN
    go(10)
    pick("walker")
    ops.armature.select_all()
    assert ops.anim.keys_paste() == FIN
    assert near(ankle("walker"), want, 1e-2), (ankle("walker"), want)


def an_independent_angle_under_the_new_rest():
    for op in ("apply_pose_as_rest", "apply_selected_as_rest"):
        ops.wm.read_homefile(confirmed="1")
        add_bones(("arm", (0, 0), (1, 0), ""), ("tray", (1, 0), (1.5, 0), "arm"))
        layers.active = named("rig")
        assert ops.armature.constraint_add(type="INDEPENDENT_ANGLE", bone="tray") == FIN
        turned_to("arm", 10, 0.8)
        turned_to("arm", 20, -0.4)
        go(0)
        reopen()

        def level():
            out = []
            for frame in (0, 10, 15, 20, 30):
                go(frame)
                (x0, y0), (x1, y1) = bone("tray")["head"], bone("tray")["tail"]
                out.append((math.atan2(y1 - y0, x1 - x0),))
            return out

        assert near(level(), [(0,)] * 5)
        go(10)
        layers.active = named("rig")
        ops.armature.select_none()
        if "selected" in op:
            named("rig").select_bone("arm")
        assert getattr(ops.armature, op)(keep_animation="1") == FIN
        assert near(level(), [(0,)] * 5), (op, level())
        go(0)
        assert near([bone("arm")["tail"]], [(math.cos(0.8), math.sin(0.8))]), bone("arm")


def a_pinned_foots_dot_moved():
    for keyed in (False, True):
        ops.wm.read_homefile(confirmed="1")
        leg()
        doc.motion_paths = True
        if keyed:
            foot_to(7, 0.6, -1.5)
        go(0)
        rest = ends()
        go(16)
        named("rig").select_bone("foot_L")
        assert ops.anim.motion_path_move(frame="16", x="0.5", y="-1.2", layer=str(named("rig").id), bone="foot_L",
                                         ik="1") == FIN
        for frame in (16, 30, 16):
            go(frame)
            assert near([bone("foot_L")["head"]], [(0.5, -1.2)], 1e-2), (keyed, frame, bone("foot_L")["head"])
        go(0)
        assert near(ends(), rest), (keyed, "the rest moved")


def a_first_key_added_on_a_path_keys_the_setup():
    add_bones(("a", (0, 0), (1, 0), ""), ("b", (1, 0), (2, 0), "a"))
    turned_to("a", 16, 0.4)
    go(0)
    reopen()
    doc.motion_paths = True
    layers.active = named("rig")
    named("rig").select_bone("b")
    go(10)
    assert ops.anim.motion_path_key_add(frame="10", layer=str(named("rig").id), bone="b") == FIN
    assert [k["frame"] for k in named("rig").keyframes('bones["b"].angle')] == [0, 10]


def mirrored_without_animation_stands_still():
    leg()
    foot_to(10, 0.9, -1.5)
    go(20)
    assert ops.armature.ik_pin_set(bone="foot_L", to="tgt") == FIN
    go(30)
    named("rig").bone_set("tgt", position=(2.6, -0.6))
    go(0)
    named("rig").name = "rig_L"
    pick("rig_L")
    assert ops.layer.symmetrize(animation="NONE") == FIN
    go(0)
    rest = ends(("foot_R",), "rig_R")
    for frame in (5, 10, 20, 25, 30, 40):
        go(frame)
        assert near(ends(("foot_R",), "rig_R"), rest), frame
    go(0)
    end = next(c for layer in json.loads(document())["document"]["layers"] if layer["name"] == "rig_R"
               for b in layer["bones"] if b["name"] == "foot_R" for c in b["constraints"] if c["type"] == "IK_END")
    assert not end.get("pin_keys") and len(end.get("path_keys", [])) <= 1, end


def no_weights_to_take_off():
    add_bones(("a", (0, 0), (0, 1), ""))
    in_rig("x")
    layers.active = named("x")
    named("rig").select_bone("a")
    named("x").select_points(range(4))
    ops.wm.tool_weight_select()
    named("rig").select_bone("a")
    ops.weight.assign(weight="0")
    reopen()
    layers.active = named("x")
    named("x").select_points(range(4))
    ops.wm.save_copy(filepath=path)
    before = json.loads(document())["document"]["layers"]
    for op in ("remove_all", "clear"):
        assert getattr(ops.weight, op)() == NO, op
        assert json.loads(document())["document"]["layers"] == before, op


def a_reference_moved_aside_keeps_its_place():
    """Its original on a bone, itself elsewhere: broken, it shows where it did on every frame."""
    for at in (0, 10):
        ops.wm.read_homefile(confirmed="1")
        add_bones(("a", (0, 0), (0, 1), ""))
        in_rig("ball", 0.5)
        layers.active = named("ball")
        assert ops.layer.parent_bone_set(bone="a") == FIN
        go(10)
        named("rig").bone_set("a", angle=0.8)
        go(0)
        pick("ball")
        assert ops.layer.make_reference() == FIN
        layers.active.name = "ref"
        named("ref").location_x = 0.6
        reopen()
        want = corner("ref", range(0, 13))
        assert math.dist(want[0], want[-1]) > 0.3, want
        go(at)
        pick("ref")
        assert ops.layer.break_reference() == FIN
        now = corner("ref", range(0, 13))
        assert all(math.dist(p, q) < 2e-3 for p, q in zip(now, want)), (at, now, want)
        assert named("ref").parent_bone == "a"


def saved(name):
    """A layer as the file holds it."""
    def layers_in(held):
        for layer in held:
            yield layer
            yield from layers_in(layer.get("children", []))
    return next(l for l in layers_in(json.loads(document())["document"]["layers"]) if l["name"] == name)


def a_copy_of_a_drawing_with_a_place_of_its_own():
    """Its original on a bone and off the middle: broken on any frame, itself or a group around it, it shows where it did."""
    for grouped in (False, True):
        for at in (0, 10):
            ops.wm.read_homefile(confirmed="1")
            add_bones(("a", (0, 0), (0, 1), ""))
            in_rig("ball")
            named("ball").location_x, named("ball").location_y = 0.5, 0.2
            layers.active = named("ball")
            assert ops.layer.parent_bone_set(bone="a") == FIN
            if grouped:
                pick("ball")
                assert ops.layer.group() == FIN
                layers.active.name = "held"
            turned_to("a", 10, 0.8)
            turned_to("a", 20, -0.5)
            go(0)
            pick("held" if grouped else "ball")
            assert ops.layer.make_reference() == FIN
            layers.active.name = "ref"
            if not grouped:
                named("ref").location_x = 1.1
            reopen()
            copied = "copied" if grouped else "ref"
            if grouped:
                named("ref").children[0].name = copied
            want = corner(copied, range(0, 25))
            assert math.dist(want[0], want[10]) > 0.3, want
            go(at)
            pick("ref")
            assert ops.layer.break_reference() == FIN
            now = corner(copied, range(0, 25))
            assert all(math.dist(p, q) < 2e-3 for p, q in zip(now, want)), (grouped, at, now, want)
            # In its group, where its original is in its own, nothing has to move: no keys.
            assert bool(saved(copied).get("position_keys")) == (not grouped), (grouped, at, saved(copied))


def a_copy_turned_over_or_stretched_keeps_its_way():
    """Turned over, stretched unevenly, turned or tilted beside its original on a bone: broken, it shows as it did."""
    for deform in ("LAYER", "POINTS"):
        for change in ({"scale_x": -1}, {"scale_x": 1.6, "scale_y": 0.7}, {"scale_x": -0.6, "scale_y": 1.3, "rotation": 35},
                       {"scale_y": 1.5, "shear_x": 20}):
            ops.wm.read_homefile(confirmed="1")
            add_bones(("a", (0, 0), (0, 1), ""))
            in_rig("ball", 0.5)
            layers.active = named("ball")
            assert ops.layer.parent_bone_set(bone="a", deform=deform) == FIN
            turned_to("a", 10, 0.8)
            # More than a whole turn, the other way.
            turned_to("a", 24, -7)
            go(0)
            pick("ball")
            assert ops.layer.make_reference() == FIN
            layers.active.name = "ref"
            named("ref").location_x = 1.5
            for name, value in change.items():
                setattr(named("ref"), name, value)
            reopen()

            def shows():
                out = []
                for frame in range(0, 27):
                    go(frame)
                    out += [tuple(p[:2]) for p in named("ref").shown()[0]]
                go(0)
                return out

            want = shows()
            pick("ref")
            assert ops.layer.break_reference() == FIN
            assert all(math.dist(p, q) < 2e-3 for p, q in zip(shows(), want)), (deform, change)
            assert ("scale_keys" in saved("ref")) == (abs(change.get("scale_x", 1)) != abs(change.get("scale_y", 1))), change
            reopen()
            assert all(math.dist(p, q) < 2e-3 for p, q in zip(shows(), want)), (deform, change, "reopened")


def a_copy_moved_aside_keeps_its_place_in_actions():
    """The rig's actions move the bone too: broken on the main timeline or in an action, it shows where it did in each, and
    where another bone's action adds to it."""
    def shows():
        out = {}
        for action in ("", "wave", "still", "knob"):
            if action:
                enter(action)
            else:
                main()
            out[action] = corner("ref", range(0, 26))
        main()
        return out

    for at in ("", "wave"):
        ops.wm.read_homefile(confirmed="1")
        add_bones(("a", (0, 0), (0, 1), ""), ("b", (2, 0), (2, 1), ""), ("knob", (3, 0), (3, 1), ""))
        in_rig("ball", 0.5)
        layers.active = named("ball")
        assert ops.layer.parent_bone_set(bone="a") == FIN
        for action, moved in (("wave", (("a", 10, 0.6), ("a", 20, -0.4))), ("still", (("b", 10, 0.7),)),
                              ("knob", (("knob", 10, 1.0), ("a", 10, 0.5)))):
            main()
            layers.active = named("rig")
            ops.armature.select_none()
            assert ops.anim.action_new(name=action) == FIN
            for name, frame, angle in moved:
                turned_to(name, frame, angle)
        main()
        turned_to("a", 12, -0.3)
        turned_to("knob", 12, 0)
        turned_to("knob", 24, 0.8)
        go(0)
        pick("ball")
        assert ops.layer.make_reference() == FIN
        layers.active.name = "ref"
        named("ref").location_x = 1
        reopen()
        want = shows()
        assert all(math.dist(want[a][0], want[a][b]) > 0.05 for a, b in (("wave", 10), ("knob", 10), ("", 24))), want
        if at:
            enter(at)
        pick("ref")
        assert ops.layer.break_reference() == FIN
        for again in range(2):
            now = shows()
            for action in want:
                off = max(math.dist(p, q) for p, q in zip(now[action], want[action]))
                assert off < 2e-3, (at, action, off, again)
            # Keys only where it has to move for it.
            assert set(saved("ref")["position_keys_actions"]) == {"wave", "knob"}, saved("ref")
            reopen()


def one_drawing_of_a_copied_group_goes_on_following():
    """In a copy of a group on a bone, one drawing broken, grouped, wrapped, copied or its original deleted goes on
    following the bone, and the rest with it when the copy is broken after."""
    def inside(group, name):
        return next(layer for layer in named(group).children if layer.name == name)

    def shows(layer):
        out = []
        for frame in (0, 5, 10, 20):
            go(frame)
            out += [tuple(p[:2]) for p in next(l for l in layers.all() if l.id == layer).shown()[0]]
        go(0)
        return out

    def scene(deform):
        ops.wm.read_homefile(confirmed="1")
        add_bones(("a", (0, 0), (0, 1), ""))
        in_rig("one", 0.5)
        in_rig("two", 1.2)
        pick("one")
        named("two").selected = True
        assert ops.layer.group() == FIN
        layers.active.name = "held"
        assert ops.layer.parent_bone_set(bone="a", deform=deform) == FIN
        turned_to("a", 10, 0.8)
        turned_to("a", 20, -0.5)
        go(0)
        pick("held")
        assert ops.layer.make_reference() == FIN
        layers.active.name = "ref"

    for deform in ("LAYER", "POINTS"):
        for how in ("break_reference", "group", "wrap_in_switch", "delete", "copy", "own place", "whole"):
            scene(deform)
            if how == "own place":
                # (It shows where its original has it while the group is a copy.)
                inside("ref", "one").location_y = 0.4
            reopen()
            one, two = inside("ref", "one").id, inside("ref", "two").id
            want, other = shows(one), shows(two)
            assert math.dist(want[0], want[8]) > 0.3, want
            ops.layer.select_none()
            layers.active = inside("held" if how == "delete" else "ref", "one")
            if how == "copy":
                assert ops.layer.copy() == FIN and ops.layer.paste() == FIN
                one = layers.active.id
            elif how not in ("own place", "whole"):
                assert getattr(ops.layer, how)() == FIN
            assert near(shows(one), want, 2e-3) and near(shows(two), other, 2e-3), (deform, how)
            if how == "break_reference":
                assert "position_keys" not in next(l for l in saved("ref")["children"] if l["name"] == "one"), how
            reopen()
            pick("ref")
            assert ops.layer.break_reference() == FIN, (deform, how)
            assert near(shows(one), want, 2e-3) and near(shows(two), other, 2e-3), (deform, how, "the group broken")
            if how == "whole":
                # The group follows the bone, with all in it.
                assert named("ref").parent_bone == "a" and not inside("ref", "one").parent_bone


def a_copy_mirrored_moves_as_its_mirror_image():
    """A copy with a place of its own beside its original on a bone, mirrored with it or after it: the other side follows
    the other side's bone, the mirror image on every frame."""
    def shows(name):
        out = []
        for frame in range(0, 24):
            go(frame)
            out += [tuple(p[:2]) for p in named(name).shown()[0]]
        go(0)
        return out

    for change in ({"scale_x": 0.5}, {"scale_x": 1.5, "location_y": 0.3, "shear_x": 15}):
        for together in (True, False):
            ops.wm.read_homefile(confirmed="1")
            add_bones(("arm_L", (-0.3, 0), (-1.3, 0), ""), ("arm_R", (0.3, 0), (1.3, 0), ""))
            in_rig("ball_L", -1.2)
            layers.active = named("ball_L")
            assert ops.layer.parent_bone_set(bone="arm_L") == FIN
            left, right = bone("arm_L")["angle"], bone("arm_R")["angle"]
            for frame, turn in ((10, 0.4), (20, -0.6)):
                turned_to("arm_L", frame, left + turn)
                turned_to("arm_R", frame, right - turn)
            go(0)
            pick("ball_L")
            assert ops.layer.make_reference() == FIN
            layers.active.name = "copy_L"
            for name, value in change.items():
                setattr(named("copy_L"), name, value)
            reopen()
            if not together:
                pick("ball_L")
                assert ops.layer.symmetrize() == FIN
            pick("copy_L")
            named("ball_L").selected = together
            assert ops.layer.symmetrize() == FIN
            want = [(-x, y) for x, y in shows("copy_L")]
            assert math.dist(want[0], want[80]) > 0.1, want
            assert near(shows("copy_R"), want, 2e-3), (change, together)


def a_copy_that_bends_from_elsewhere_says_so():
    """Weighted to bones and moved aside, a copy broken bends from where it is: it says so. Where its original is, not, nor
    where the bones hold still."""
    for aside, turned, how in ((True, True, "broken"), (False, True, "broken"), (True, False, "broken"),
                               (True, True, "original deleted"), (False, True, "original deleted")):
        ops.wm.read_homefile(confirmed="1")
        add_bones(("a", (0, 0), (0, 1), ""), ("b", (0, 1), (0, 2), "a"))
        in_rig("ball", 0.5)
        layers.active = named("ball")
        named("ball").select_points(range(4))
        assert ops.weight.automatic(points="ALL") == FIN
        if turned:
            go(10)
            named("rig").bone_set("b", angle=2.2)
            go(0)
        pick("ball")
        assert ops.layer.make_reference() == FIN
        layers.active.name = "ref"
        if aside:
            named("ref").location_x = 0.6
        reopen()
        said = wm.banner_report()[0]
        pick("ref" if how == "broken" else "ball")
        assert (ops.layer.break_reference() if how == "broken" else ops.layer.delete()) == FIN
        now = wm.banner_report()
        assert (now[0] != said and "moves with the bones" in now[3]) == (aside and turned), (how, now)
    # One hung from a bone and driven aside: a driven place can't be keyed to be where it was, so it says so too. Keyed aside, or its bones
    # still, not.
    for driven, turned in ((True, True), (False, True), (True, False)):
        ops.wm.read_homefile(confirmed="1")
        add_bones(("a", (0, 0), (0, 1), ""), ("b", (0, 1), (0, 2), "a"))
        in_rig("ball", 0.5)
        layers.active = named("ball")
        assert ops.layer.parent_bone_set(bone="b") == FIN
        if turned:
            go(10)
            named("rig").bone_set("b", angle=2.2)
            named("rig").bone_set("a", angle=2.0)
            go(0)
        pick("ball")
        assert ops.layer.make_reference() == FIN
        layers.active.name = "ref"
        if driven:
            reads = {"name": "r", "layer": named("rig").id, "path": 'bones["a"].angle', "component": -1}
            assert ops.anim.driver_add(layer=str(named("ref").id), path="position", component="0", expression="r * .5",
                                       vars=json.dumps([reads])) == FIN
        else:
            named("ref").location_x = 0.6
        reopen()
        said = wm.banner_report()[0]
        pick("ref")
        assert ops.layer.break_reference() == FIN
        now = wm.banner_report()
        assert (now[0] != said and "moves with the bones" in now[3]) == (driven and turned), (driven, turned, now)


def a_copy_of_a_text_keeps_its_words():
    """A live copy of a group shows its text whole; broken, or its original made letters, it is a text with those words."""
    def scene():
        ops.wm.read_homefile(confirmed="1")
        ops.layer.new_text(text="Hello there", size="0.3", x="0", y="0")
        layers.active.name = "words"
        assert ops.layer.group() == FIN
        layers.active.name = "g"
        assert ops.layer.make_reference() == FIN
        layers.active.name = "copy"

    def original():
        return next(l for l in layers.all() if l.type == "TEXT" and l.parent and l.parent.name == "g")

    def copied():
        return next(l for l in layers.all() if l.type == "TEXT" and l.parent and l.parent.name == "copy")

    scene()
    points, bounds = copied().point_count, original().text_bounds
    assert points == original().point_count > 0
    assert "text" not in wm.banner_report()[3] or "nothing" not in wm.banner_report()[3], wm.banner_report()
    assert copied().text_body == "Hello there" and copied().text_bounds == bounds, copied().text_bounds
    copied().text_body = "Other"
    go(1), go(0)
    assert copied().text_body == "Hello there" and copied().point_count == points, "its words are its original's"
    original().text_body = "Hello you"
    go(1), go(0)
    assert copied().text_body == "Hello you" and copied().point_count == original().point_count
    # Broken, it is a text of its own.
    pick("copy")
    assert ops.layer.break_reference() == FIN
    points = copied().point_count
    assert copied().text_body == "Hello you" and points > 0
    copied().text_align = "CENTER"
    assert copied().text_body == "Hello you" and copied().point_count == points
    # Its original made letters or words: it keeps what it showed, saved and opened too.
    for split in ("LETTERS", "WORDS"):
        scene()
        points = copied().point_count
        layers.active = original()
        assert ops.text.convert_to_vectors(split=split) == FIN
        reopen()
        assert copied().text_body == "Hello there" and copied().point_count == points, (split, copied().point_count)


def a_copy_of_a_text_turns_once_in_a_group():
    """A group on a bone carries a text whole, whatever its Deform bends drawings by: a live copy of it, and the text in a
    live copy of the group, are drawn turned by the bone once, not a second time as points."""
    def pictures(deform):
        ops.wm.read_homefile(confirmed="1")
        add_bones(("a", (0, 0), (0, 1), ""))
        layers.active = named("rig")
        ops.layer.new_text(text="I", size="0.4", x="0.5", y="0.2")
        layers.active.name = "words"
        if named("words").parent is None:
            assert ops.layer.move_to_group(group=str(named("rig").id)) == FIN
        pick("words")
        assert ops.layer.group() == FIN
        layers.active.name = "g"
        assert ops.layer.parent_bone_set(bone="a", deform=deform) == FIN
        turned_to("a", 10, 2.4)
        go(0)
        pick("g")
        assert ops.layer.make_reference() == FIN
        layers.active.name = "copy"
        named("copy").location_x = 0.6
        out = []
        for frame in (0, 5, 10):
            go(frame)
            assert ops.export.svg(filepath=path + ".svg") == FIN
            with open(path + ".svg") as f:
                out.append(f.read())
        words = [layer for layer in layers.all() if layer.type == "TEXT"]
        return out, [[p[:2] for p in w.shown()[0]] for w in words]

    whole, points = pictures("LAYER"), pictures("POINTS")
    assert whole[0][0] != whole[0][2] and points[0] == whole[0], "drawn as in a group moved whole"
    assert all(near(a, b) for a, b in zip(points[1], whole[1])), "and its points are where they are drawn"


def a_copy_in_a_group_on_a_bone_keeps_its_place():
    """In a group whose bone bends the drawings in it (Deform: Points), a live copy moved aside or turned over, of a drawing
    or of a group there, shows where it did once broken, or once its original is deleted, in an action too. So do the
    drawings of a bone layer in that group, which the bone doesn't move."""
    def shows():
        out = []
        for action in ("", "wave"):
            enter(action) if action else main()
            for frame in (0, 5, 10, 15, 20):
                go(frame)
                out += [p[:2] for layer in layers.all() if layer.type == "VECTOR" and layer.id in copies
                        for p in layer.shown()[0]]
        main()
        return out

    def drawings(layer):
        return {layer.id} if layer.type == "VECTOR" else {i for child in layer.children for i in drawings(child)}

    for of in ("ball", "inner", "inner with bones"):
        for change in ("aside", "over", "keyed"):
            for how in ("break", "delete", "one"):
                if how == "one" and of == "ball":
                    continue
                source = of.split()[0]
                ops.wm.read_homefile(confirmed="1")
                add_bones(("a", (0, 0), (0, 1), ""))
                in_rig("ball", 0.5)
                pick("ball")
                for name in ("inner", "outer"):
                    assert ops.layer.group() == FIN
                    layers.active.name = name
                assert ops.layer.parent_bone_set(bone="a", deform="POINTS") == FIN
                if of != source:
                    layers.active = named("inner")
                    assert ops.layer.new_bone() == FIN
                    layers.active.name = "small rig"
                    ops.layer.move_to_group(group=str(named("inner").id))
                    layers.active = named("small rig")
                    square("still", 1.0)
                    ops.layer.move_to_group(group=str(named("small rig").id))
                    assert named("still").parent.parent.name == "inner"
                layers.active = named("rig")
                assert ops.anim.action_new(name="wave") == FIN
                turned_to("a", 10, 2.2)
                main()
                turned_to("a", 10, 0.8)
                turned_to("a", 20, 2.0)
                go(0)
                pick(source)
                assert ops.layer.make_reference() == FIN
                layers.active.name = "copy"
                if change == "over":
                    named("copy").scale_x = -1.0
                else:
                    named("copy").location_x = 0.6
                if change == "keyed":
                    go(10)
                    named("copy").location_x = 0.2
                reopen()
                copies = drawings(named("copy"))
                assert len(copies) == (2 if of != source else 1)
                was = shows()
                if how == "one":
                    layers.active = next(layer for layer in named("copy").children if layer.type == "VECTOR")
                    assert ops.layer.break_reference() == FIN
                    assert near(shows(), was, 2e-3), (of, change, "one drawing of it")
                if how == "delete":
                    pick(source)
                    assert ops.layer.delete() == FIN
                else:
                    pick("copy")
                    assert ops.layer.break_reference() == FIN
                assert "moves with the bones" not in wm.banner_report()[3], wm.banner_report()
                now = shows()
                assert near(now, was, 2e-3), (of, change, how, max(math.dist(a, b) for a, b in zip(now, was)))


def a_copy_beside_a_group_a_bone_carries_stays_with_its_driver():
    """A drawing in a group a turning bone carries whole (Deform: Layer), driven; its copy, put in the bone layer beside the group,
    doesn't turn with that bone. Broken it doesn't either, and goes on being driven. With the points bent by the bone it shows that,
    and goes on with it. A copy of a group moved by a driver of its own keeps what it holds in place on the bone."""
    def scene(deform, of, target, path, two_way=False):
        ops.wm.read_homefile(confirmed="1")
        doc.auto_key = True
        ops.anim.keys_deselect_all()
        ops.anim.keys_interpolation_set(interp="LINEAR", hold="0", interval="1")
        square("leader", 2.)
        go(10)
        named("leader").rotation = 25
        go(0)
        add_bones(("a", (0, 0), (0, 1), ""), ("b", (0, 1), (0, 2), "a"))
        in_rig("ball", 0.2)
        ids = {"ball": named("ball").id}
        for name, inside in (("group", "ball"), ("outer", "group"))[:2 if of == "outer" else 1]:
            pick(inside)
            assert ops.layer.group() == FIN
            layers.active.name = name
            ids[name] = layers.active.id
        pick("group")
        assert ops.layer.parent_bone_set(bone="b", deform=deform) == FIN
        go(10)
        named("rig").bone_set("b", angle=2.2)
        go(0)
        pick(of)
        assert ops.layer.make_reference() == FIN
        layers.active.name = "ref"
        ids["ref"] = layers.active.id
        if named("ref").parent.name != "rig":
            assert ops.layer.move_to_group(group=str(named("rig").id)) == FIN
        reads = {"name": "r", "layer": named("leader").id, "path": "rotation", "component": -1}
        number = {"component": "0"} if path == "position" else {}
        assert ops.anim.driver_add(layer=str(ids[target]), path=path, expression="r" if path == "rotation" else "r * .02",
                                   vars=json.dumps([reads]), **number) == FIN
        if two_way:
            assert ops.anim.driver_two_way(layer=str(ids[target]), path=path, **number) == FIN
        reopen()
        return ids

    def drawing(layer):
        return layer if layer.point_count else next(d for d in map(drawing, layer.children) if d)

    def shows(ids):
        out = []
        for frame in (0, 3, 7, 10, 12):
            go(frame)
            out += [p[:2] for p in drawing(next(l for l in layers.all() if l.id == ids["ref"])).shown()[0]]
        go(0)
        return out

    def broken(ids, how):
        layers.active = next(l for l in layers.all() if l.id == ids["ref" if how == "break" else of])
        for layer in layers.all():
            layer.selected = layer.id == layers.active.id
        assert (ops.layer.break_reference() if how == "break" else ops.layer.delete()) == FIN

    for deform, of, target, path in (("LAYER", "ball", "ball", "rotation"), ("LAYER", "ball", "ball", "position"),
                                     ("POINTS", "ball", "ball", "rotation"), ("LAYER", "outer", "ref", "rotation"),
                                     ("LAYER", "outer", "ref", "position")):
        for how in ("break", "delete"):
            for two_way in (False, True) if target == "ball" and path == "rotation" else (False,):
                what = (deform, of, target, path, how, two_way)
                ids = scene(deform, of, target, path, two_way)
                was = shows(ids)
                broken(ids, how)
                assert "moves with the bones" not in wm.banner_report()[3], (what, wm.banner_report())
                now = shows(ids)
                assert near(now, was, 2e-3), (what, max(math.dist(a, b) for a, b in zip(now, was)))
                # (Driven still: the leader turned more, it goes along.)
                go(10)
                before = [p[:2] for p in drawing(named("ref")).shown()[0]]
                named("leader").rotation = 60
                go(9)
                go(10)
                assert not near([p[:2] for p in drawing(named("ref")).shown()[0]], before, .05), what
    # Bent by the bone, turned and moved aside: the driver's number can't be keyed to keep it there, so it says so.
    of = "ball"
    ids = scene("POINTS", "ball", "ball", "position")
    named("ref").rotation = 20
    reopen()
    was = shows(ids)
    broken(ids, "break")
    assert "moves with the bones" in wm.banner_report()[3], wm.banner_report()
    assert not near(shows(ids), was, 2e-3)
    # In a copy of a group, the drawing put outside the copy of the group on the bone: it stays, the original deleted too.
    of = "outer"
    for how in ("break", "delete"):
        ids = scene("LAYER", "outer", "ball", "rotation")
        inner = drawing(named("ref"))
        pick_id = inner.id
        for layer in layers.all():
            layer.selected = layer.id == pick_id
        layers.active = inner
        assert ops.layer.move_to_group(group=str(ids["ref"])) == FIN
        reopen()
        was = shows(ids)
        broken(ids, how)
        now = shows(ids)
        assert near(now, was, 2e-3), (how, max(math.dist(a, b) for a, b in zip(now, was)))


def a_drawing_moved_to_another_group_in_a_copy_stays_where_it_showed():
    """In a copied group a drawing shows as its original does, moves of the group that one is in included, whatever group it was put
    in there and whatever place it has of its own. Broken, or the original deleted, it goes on showing there, a drawing drawn in the
    copy stays too, and what no key can hold is said."""
    def scene(moved, put, own, drawn, driven):
        ops.wm.read_homefile(confirmed="1")
        doc.auto_key = True
        ops.anim.keys_deselect_all()
        ops.anim.keys_interpolation_set(interp="LINEAR", hold="0", interval="1")
        square("leader", 3.)
        go(10)
        named("leader").rotation = 25
        go(0)
        square("ball", .2)
        ids = {"ball": layers.active.id}
        for name, inside in (("inner", "ball"), ("outer", "inner")):
            pick(inside)
            assert ops.layer.group() == FIN
            layers.active.name = name
            ids[name] = layers.active.id
        if moved == "placed":
            named("inner").location_x = .3
        elif moved == "driven":
            reads = {"name": "r", "layer": named("leader").id, "path": "rotation", "component": -1}
            assert ops.anim.driver_add(layer=str(ids["inner"]), path="rotation", expression="r", vars=json.dumps([reads])) == FIN
        elif moved:
            go(10)
            named("inner").location_x = .5
            named("inner").rotation = 40
            go(0)
        pick("outer")
        assert ops.layer.make_reference() == FIN
        layers.active.name = "ref"
        ids["ref"] = layers.active.id
        inner = named("ref").children[0]
        ids["ref inner"], ids["ref ball"] = inner.id, inner.children[0].id
        if put:
            alone(ids["ref ball"])
            assert ops.layer.move_to_group(group=str(ids["ref"])) == FIN
        if own:
            the(ids[own]).location_y = .2
        if drawn:
            square("drawn", -.4)
            ids["drawn"] = layers.active.id
            alone(ids["drawn"])
            assert ops.layer.move_to_group(group=str(ids["ref inner"])) == FIN
        if driven:
            reads = {"name": "r", "layer": named("leader").id, "path": "rotation", "component": -1}
            assert ops.anim.driver_add(layer=str(ids["ref ball"]), path="rotation", expression="r", vars=json.dumps([reads])) == FIN
        reopen()
        return ids

    def the(which):
        return next(layer for layer in layers.all() if layer.id == which)

    def alone(which):
        for layer in layers.all():
            layer.selected = layer.id == which
        layers.active = the(which)

    def shows(ids):
        out = []
        for frame in (0, 3, 7, 10, 12):
            go(frame)
            out += [p[:2] for name in ("ref ball", "drawn") if name in ids for p in the(ids[name]).shown()[0]]
        go(0)
        return out

    for moved, put, own, drawn in (("placed", True, "", False), ("keyed", True, "", False), ("driven", True, "", False),
                                   ("", False, "ref ball", False), ("keyed", True, "ref ball", False),
                                   ("keyed", False, "ref inner", False), ("keyed", False, "ref inner", True)):
        for how in ("ref", "ref ball", "outer"):
            what = (moved, put, own, drawn, how)
            ids = scene(moved, put, own, drawn, False)
            was = shows(ids)
            alone(ids[how])
            assert (ops.layer.delete() if how == "outer" else ops.layer.break_reference()) == FIN
            assert "check the other frames" not in wm.banner_report()[3], (what, wm.banner_report())
            now = shows(ids)
            assert near(now, was, 2e-3), (what, max(math.dist(a, b) for a, b in zip(now, was)))
            if moved == "placed":
                assert not list(the(ids["ref ball"]).key_frames), (what, "no keys for what stands still")
    # A driver of its own, which a copy in a group doesn't show, puts it from then on: said.
    for how in ("ref", "ref ball", "outer"):
        ids = scene("", False, "", False, True)
        alone(ids[how])
        assert (ops.layer.delete() if how == "outer" else ops.layer.break_reference()) == FIN
        assert "its driver puts it" in wm.banner_report()[3], (how, wm.banner_report())


for test in (a_reference_follows_its_originals_bone, a_reference_changes_drawings_with_its_original,
             a_reference_with_follow_animation_off_stays_still, symmetrized_in_a_reference_of_a_pair,
             a_reference_mirrored_keeps_moving, bones_copied_with_an_action_open, a_pinned_foots_pose_copied_between_keys,
             a_pinned_foots_arc_pasted_into_another_character, an_independent_angle_under_the_new_rest,
             a_pinned_foots_dot_moved, a_first_key_added_on_a_path_keys_the_setup, mirrored_without_animation_stands_still,
             no_weights_to_take_off, a_reference_moved_aside_keeps_its_place,
             a_copy_of_a_drawing_with_a_place_of_its_own, a_copy_turned_over_or_stretched_keeps_its_way,
             a_copy_moved_aside_keeps_its_place_in_actions,
             one_drawing_of_a_copied_group_goes_on_following,
             a_copy_mirrored_moves_as_its_mirror_image,
             a_copy_that_bends_from_elsewhere_says_so, a_copy_of_a_text_keeps_its_words,
             a_copy_of_a_text_turns_once_in_a_group, a_copy_in_a_group_on_a_bone_keeps_its_place,
             a_copy_beside_a_group_a_bone_carries_stays_with_its_driver,
             a_drawing_moved_to_another_group_in_a_copy_stays_where_it_showed):
    section(test)
assert not failed, failed
print("test_references_go_on: ok")
