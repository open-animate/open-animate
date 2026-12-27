"""What shows on the keyed frames stays through an edit that promises it: Parent to Bone and weights with Keep Animation
(with action bones playing, and a drawing that followed its bone as a whole), Apply Pose as Rest with a foot pinned, a key
added to or not there to delete on a pinned point's path. A layer's draw order set where an action bone changes it, or
changed by two at once. Frame by Frame made with an action open. A bone's driver deleted, and a layer's eye linked two ways.

Run with:  OpenAnimate --background --python tests/test_poses_kept.py
"""

import json
import math
import os
import tempfile
import traceback
import zipfile

import oanim

ops, layers, doc, wm = oanim.ops, oanim.data.layers, oanim.data.document, oanim.wm
FIN, NO = {"FINISHED"}, {"CANCELLED"}
path = os.path.join(tempfile.mkdtemp(prefix="oanim_poses_kept_"), "scene.oanim")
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


def bone(name):
    return next(b for b in named("rig").bones if b["name"] == name)


def pick(name):
    for layer in layers.all():
        layer.selected = layer.name == name
    layers.active = named(name)


def rig(*bones):
    ops.layer.new_bone()
    layers.active.name = "rig"
    for name, head, tail, parent in bones:
        assert ops.armature.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]),
                                     tail_y=repr(tail[1]), parent=parent) == FIN
        ops.armature.select_none()


def drawing(name, x=0.2, y=0.2, bone="", **how):
    layers.active = named("rig")
    ops.layer.new()
    layers.active.name = name
    layers.active.add_curve([(x, y), (x + 0.4, y), (x + 0.4, y + 0.4), (x, y + 0.4)], closed=True, fill=True)
    if named(name).parent is None:
        ops.layer.move_to_group(group=str(named("rig").id))
    pick(name)
    if bone:
        assert ops.layer.parent_bone_set(bone=bone, **how) == FIN


def pose(name, frame, **values):
    go(frame)
    named("rig").bone_set(name, **values)


def saved():
    ops.wm.save_copy(filepath=path)
    return json.loads(zipfile.ZipFile(path).read("document.json"))["document"]


def reopen():
    ops.wm.save_copy(filepath=path)
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN


def shown(name, frames):
    out = {}
    for frame in frames:
        go(frame)
        out[frame] = [tuple(p[:2]) for p in named(name).shown()[0]]
    return out


def off(a, b):
    return max(math.dist(p, q) for f in a for p, q in zip(a[f], b[f]))


def dial(name, edit):
    """An action bone's action, `edit` made on its frame 10, played on the main timeline by turning the bone."""
    layers.active = named("rig")
    ops.armature.select_none()
    named("rig").select_bone(name)
    assert ops.anim.action_new(name=name, action_bone="1") == FIN
    pose(name, 10, angle=1.0)
    edit()
    go(0)
    ops.anim.action_set(name="")


def parent_to_bone_under_action_bones():
    def by_layer():
        named("x").location_y = 0.5

    def by_bone():
        named("rig").bone_set("a", angle=0.5)

    for edit in (by_layer, by_bone):
        ops.wm.read_homefile(confirmed="1")
        rig(("a", (0, 0), (1, 0), ""), ("b", (0, 2), (1, 2), ""), ("dial", (4, 0), (5, 0), ""))
        drawing("x", bone="a")
        pose("a", 7, angle=0.6)
        pose("b", 7, angle=-0.4)
        dial("dial", edit)
        pose("dial", 7, angle=0.7)
        go(0)
        reopen()
        before = shown("x", (0, 7, 16))
        go(0)
        pick("x")
        assert ops.layer.parent_bone_set(bone="b", keep_animation="1") == FIN
        assert off(before, shown("x", (0, 7, 16))) < 2e-3, (edit.__name__, off(before, shown("x", (0, 7, 16))))


def weights_on_a_drawing_that_followed_whole():
    for give in (lambda: ops.weight.automatic(bones="SELECTED", keep_animation="1"),
                 lambda: ops.weight.assign(weight="1", keep_animation="1")):
        ops.wm.read_homefile(confirmed="1")
        rig(("hip", (0, 0), (0, 0.5), ""), ("a", (0, 0), (1, 0), "hip"), ("b", (0, 1), (1, 1), "hip"))
        drawing("x", bone="a", deform="LAYER")
        pose("a", 10, angle=0.6)
        pose("b", 10, angle=-0.3)
        go(0)
        before = shown("x", (0, 10, 20))
        go(0)
        pick("x")
        ops.mesh.select_all()
        named("rig").select_bone("b")
        assert give() == FIN
        assert off(before, shown("x", (0, 10, 20))) < 2e-3, off(before, shown("x", (0, 10, 20)))


def leg(base):
    rig(("root", (0, -1), (0, -0.6), ""), ("pelvis", (0, 0), (0.05, 0.5), "root"), ("thigh", (0.3, 0), (0.42, -1), "pelvis"),
        ("calf", (0.42, -1), (0.3, -2), "thigh"), ("foot", (0.3, -2), (0.6, -2.05), "calf"))
    if base:
        assert ops.armature.ik_base_add(bone="pelvis") == FIN
    assert ops.armature.ik_end_add(bone="foot") == FIN
    assert ops.armature.ik_pin_set(bone="foot", to="SCENE") == FIN


def apply_pose_as_rest_with_a_foot_pinned():
    def joints():
        out = {}
        for frame in (10, 20):
            go(frame)
            out[frame] = [tuple(bone(n)[end]) for n in ("pelvis", "thigh", "calf", "foot") for end in ("head", "tail")]
        return out

    for base, turn, freeze in ((True, 0.0, True), (True, 0.25, False), (False, 0.25, False)):
        ops.wm.read_homefile(confirmed="1")
        doc.auto_freeze_keys = freeze
        leg(base)
        at = bone("pelvis")["position"]
        pose("pelvis", 10, position=(at[0] - 0.4, at[1]), angle=bone("pelvis")["angle"] + turn)
        pose("pelvis", 20, position=(at[0] - 0.2, at[1]), angle=bone("pelvis")["angle"] - turn)
        go(0)
        reopen()
        before = joints()
        go(10)
        layers.active = named("rig")
        assert ops.armature.apply_pose_as_rest(keep_animation="1") == FIN
        assert off(before, joints()) < 3e-3, (base, turn, off(before, joints()))


def path_of_a_pinned_point(action=False):
    rig(("pelvis", (0, 0), (0, 0.4), ""), ("thigh", (0.15, 0), (0.3, -1), "pelvis"), ("calf", (0.3, -1), (0.2, -2), "thigh"))
    assert ops.armature.ik_end_add(bone="calf") == FIN
    assert ops.armature.ik_pin_set(bone="calf", to="SCENE") == FIN
    if action:
        assert ops.anim.action_new(name="act", action_bone="0") == FIN
    for frame in (10, 20) if action else (20,):
        pose("thigh", frame, angle=bone("thigh")["angle"] + 0.3)
        pose("calf", frame, angle=bone("calf")["angle"] - 0.8)
    go(0)
    doc.motion_paths = True
    named("rig").select_bone("calf")
    return dict(layer=str(named("rig").id), bone="calf", ik="1")


def a_key_on_a_pinned_path_leaves_the_poses_after_it():
    def tips():
        out = {}
        for frame in (0, 5, 10, 15, 20, 24):
            go(frame)
            out[frame] = [tuple(bone("calf")["tail"])]
        return out

    target = path_of_a_pinned_point()
    before = tips()
    go(10)
    assert ops.anim.motion_path_key_add(frame="10", type="KEYFRAME", **target) == FIN
    assert off(before, tips()) < 2e-3, (before, tips())


def no_key_to_delete_on_a_pinned_path_in_an_action():
    target = path_of_a_pinned_point(action=True)
    path_keys = lambda: [k for c in named("rig").bone_constraints("calf") if c["type"] == "IK_END" for k in c["path_keys"]]
    had = path_keys()
    go(5)
    assert ops.anim.motion_path_key_delete(frame="5", **target) == NO
    assert path_keys() == had, (had, path_keys())


def ordered(second=None):
    rig(("dial", (4, 0), (5, 0), ""), ("other", (4, 1), (5, 1), ""))
    for i, name in enumerate("xyz"):
        drawing(name, 0.1 * i, 0.1 * i)

    def order(mode, target):
        pick("x")
        assert ops.layer.draw_order_set(mode=mode, target=target) == FIN

    dial("dial", lambda: order("FRONT", "y"))
    if second:
        dial("other", lambda: order(*second))
        pose("other", 12, angle=1.1)
    pose("dial", 12, angle=1.1)
    go(0)
    reopen()


def orders():
    out = []
    for frame in (0, 5, 12, 15):
        go(frame)
        out.append(tuple(named("x").draw_order))
    return out


NORMAL, FRONT, BEHIND = ("NORMAL", ""), ("FRONT", "y"), ("BEHIND", "z")


def draw_order_set_where_an_action_bone_changes_it():
    ordered()
    assert orders() == [NORMAL, NORMAL, FRONT, FRONT], orders()
    go(12)
    pick("x")
    assert ops.layer.draw_order_set(mode="BEHIND", target="z") == FIN
    assert tuple(named("x").draw_order) == BEHIND
    assert orders() == [NORMAL, NORMAL, BEHIND, BEHIND], orders()


def draw_order_from_two_places():
    ordered(BEHIND)
    assert orders() == [NORMAL, NORMAL, FRONT, FRONT], orders()
    ops.wm.read_homefile(confirmed="1")
    ordered(FRONT)
    assert orders() == [NORMAL, NORMAL, FRONT, FRONT], orders()
    ops.wm.read_homefile(confirmed="1")
    ordered()
    go(5)
    pick("x")
    assert ops.layer.draw_order_set(mode="BEHIND", target="z") == FIN
    assert orders() == [NORMAL, BEHIND, BEHIND, BEHIND], ("its own key wins", orders())


def frame_by_frame_made_with_an_action_open():
    rig(("a", (0, 0), (1, 0), ""))
    drawing("x")
    layers.active = named("rig")
    assert ops.anim.action_new(name="wave", action_bone="0") == FIN
    go(3)
    pick("x")
    assert ops.layer.convert_to_fbf() == FIN
    assert doc.action == "wave" and named("x").frame_by_frame
    for action in ("wave", ""):
        ops.anim.action_set(name=action)
        for frame in (0, 1, 9):
            go(frame)
            assert named("x").point_count == 4, (action, frame, named("x").point_count)


def refused_with_an_action_open_changes_nothing():
    rig(("a", (0, 0), (1, 0), ""))
    drawing("x")
    assert ops.layer.convert_to_fbf() == FIN
    drawing("keyed whole", 0.5, 0.5)
    named("keyed whole").key_whole_drawing = True
    go(8)
    named("keyed whole").set_point(0, (0.8, 0.8))
    go(0)
    layers.active = named("rig")
    assert ops.anim.action_new(name="wave", action_bone="0") == FIN
    # (A line added in the action gets its keys on the main timeline's frames once that is gone back to.)
    named("keyed whole").add_curve([(0, 1), (0.5, 1.2), (1, 1)])
    go(3)
    pick("x")
    before, step = saved(), wm.undo_history()[1]
    assert ops.layer.convert_to_fbf() == NO
    assert wm.undo_history()[1] == step and saved() == before, "refused, but changed"
    assert doc.action == "wave"


def a_bones_driver_deleted_off_frame_0():
    def turns():
        out = []
        for frame in (0, 10, 0, 10):
            go(frame)
            out.append((round(bone("hand")["angle"], 3), round(bone("hand")["setup_angle"], 3)))
        return out

    for auto_key in (True, False):
        ops.wm.read_homefile(confirmed="1")
        doc.auto_key = True
        rig(("hand", (1, 0), (1.6, 0), ""), ("src", (4, 0), (5, 0), ""))
        id = named("rig").id
        source = [{"name": "var", "layer": id, "path": 'bones["src"].angle', "component": -1}]
        assert ops.anim.driver_add(layer=str(id), path='bones["hand"].angle', vars=json.dumps(source), expression="var") == FIN
        pose("src", 10, angle=0.8)
        go(0)
        reopen()
        doc.auto_key = auto_key
        go(10)
        assert abs(bone("hand")["angle"] - 0.8) < 1e-5
        assert ops.anim.driver_remove(layer=str(id), path='bones["hand"].angle') == FIN
        assert turns() == [(0, 0), (0.8 if auto_key else 0, 0)] * 2, (auto_key, turns())


def an_eye_linked_two_ways():
    for name in ("s", "d"):
        ops.layer.new()
        layers.active.name = name
    source = [{"name": "var", "layer": named("s").id, "path": "visible", "component": -1}]
    d = str(named("d").id)
    assert ops.anim.driver_add(layer=d, path="visible", vars=json.dumps(source), expression="var") == FIN
    assert ops.anim.driver_two_way(layer=d, path="visible") == FIN
    for eye in (False, True):
        named("d").visible = eye
        go(1)
        go(0)
        assert (named("s").visible, named("d").visible) == (eye, eye), eye


for test in (parent_to_bone_under_action_bones, weights_on_a_drawing_that_followed_whole, apply_pose_as_rest_with_a_foot_pinned,
             a_key_on_a_pinned_path_leaves_the_poses_after_it, no_key_to_delete_on_a_pinned_path_in_an_action,
             draw_order_set_where_an_action_bone_changes_it, draw_order_from_two_places, frame_by_frame_made_with_an_action_open,
             refused_with_an_action_open_changes_nothing,
             a_bones_driver_deleted_off_frame_0, an_eye_linked_two_ways):
    section(test)
assert not failed, failed
print("test_poses_kept: ok")
