"""A mask, driver or timeline copied in one file never lands on another file's layers that happen to have the same ids; Hold,
Interval and Cycle set for new keys don't change a motion a command says it keeps; and the stamps kept for a line as it was
before each step of a drag are let go of.

Run with:  OpenAnimate --background --python tests/test_links_and_keys_kept.py
"""

import os
import tempfile

import _oanim
import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
FIN, NO = {"FINISHED"}, {"CANCELLED"}
SETTINGS = ({"interp": "CYCLE"}, {"hold": "3"}, {"interval": "4"})
WORK = tempfile.mkdtemp(prefix="oanim_links_")
SQUARE = [(0, 0), (.4, 0), (.4, .4), (0, .4)]


def go(frame):
    doc.frame_current = frame


def by(name):
    return next(layer for layer in layers.all() if layer.name == name)


def new_file(*names):
    ops.wm.read_homefile(confirmed="1")
    go(0)
    doc.auto_key, doc.auto_freeze_keys = True, False
    for i, name in enumerate(names):
        if i:
            ops.layer.new()
        layers.active.name = name
        layers.active.add_curve(SQUARE, closed=True, fill=True)


def reopen():
    path = os.path.join(WORK, "scene.oanim")
    assert ops.wm.save_copy(filepath=path) == FIN
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN
    return path


def masked_by(name):
    return [step["layers"] for mask in by(name).masks for step in mask["steps"]]


def new_keys(**settings):
    ops.anim.keys_deselect_all()
    assert ops.anim.keys_interpolation_set(**settings) == FIN


def plain():
    new_keys(interp="SMOOTH", hold="0", interval="1")


def shown(frames, what):
    out = []
    for frame in frames:
        go(frame)
        value = what()
        out.append(tuple(round(v, 3) for v in (value if isinstance(value, (tuple, list)) else (value,))))
    go(0)
    return out


def bone(name, y):
    ops.armature.select_none()
    assert ops.armature.bone_add(name=name, head_x="0", head_y=str(y), tail_x="1", tail_y=str(y)) == FIN


# --- A mask from another file: refused, not masked by whatever has its layer's id
new_file("head", "eye")
assert ops.mask.add(layer=str(by("eye").id), sources="head", kind="SHAPE") == FIN
assert ops.mask.copy(layer=str(by("eye").id), index="0") == FIN
first = os.path.join(WORK, "first.oanim")
assert ops.wm.save_copy(filepath=first) == FIN
new_file("tree", "house", "sky")
layers.active = by("sky")
assert ops.mask.paste(layer=str(by("sky").id)) == NO and masked_by("sky") == [], masked_by("sky")
# Another version of the same file has the layer: it pastes.
assert ops.wm.open_mainfile(filepath=first, confirmed="1") == FIN
ops.layer.new()
layers.active.name = "ear"
assert ops.mask.paste(layer=str(by("ear").id)) == FIN and masked_by("ear") == [["head"]], masked_by("ear")

# --- In one file, after its masking layer was deleted: refused too
new_file("head", "eye", "ear")
assert ops.mask.add(layer=str(by("eye").id), sources="head", kind="SHAPE") == FIN
assert ops.mask.copy(layer=str(by("eye").id), index="0") == FIN
for layer in layers.all():
    layer.selected = layer.name == "head"
layers.active = by("head")
assert ops.layer.delete() == FIN
layers.active = by("ear")
assert ops.mask.paste(layer=str(by("ear").id)) == NO and masked_by("ear") == [], masked_by("ear")

# --- A driver
new_file("head", "eye")
ops.anim.driver_copy_new(layer=str(by("head").id), path="rotation")
assert ops.anim.driver_paste(layer=str(by("eye").id), path="rotation") == FIN
new_file("tree", "house", "sky")
assert ops.anim.driver_paste(layer=str(by("sky").id), path="rotation") == NO and not list(oanim.data.drivers)

# --- A timeline: onto the layers of its names, never by id alone
new_file("head", "eye")
go(10)
by("head").location_x = 1.0
go(0)
ops.anim.timeline_copy()
new_file("tree", "house", "sky")
assert ops.anim.timeline_paste() == NO, [(layer.name, layer.key_frames) for layer in layers.all()]
assert not any(layer.key_frames for layer in layers.all())
new_file("body", "neck", "head")
assert ops.anim.timeline_paste() == FIN
assert by("head").key_frames == [0, 10] and not by("body").key_frames

# --- Parent to Bone with Keep Animation keeps it, whatever is set for new keys
for settings in SETTINGS:
    plain()
    new_file("art")
    ops.layer.new_bone()
    layers.active.name = "rig"
    bone("a", 0)
    bone("c", 1)
    layers.active = by("art")
    assert ops.layer.move_to_group(group=str(by("rig").id)) == FIN
    layers.active = by("art")
    assert ops.layer.parent_bone_set(bone="a", deform="LAYER") == FIN
    for frame, angle in ((6, 1.0), (14, 0.0)):
        go(frame)
        by("rig").bone_set("a", angle=angle)
    go(0)
    reopen()
    place = lambda: by("art").to_document((1, 1))
    was = shown((3, 6, 10, 14), place)
    assert was[1] != was[3]
    new_keys(**settings)
    layers.active = by("art")
    assert ops.layer.parent_bone_set(bone="c", keep_animation="1") == FIN
    assert shown((3, 6, 10, 14), place) == was, (settings, shown((3, 6, 10, 14), place), was)

# --- Apply Pose as Rest in an action leaves the main timeline as it was
for settings in SETTINGS:
    plain()
    new_file("art")
    ops.layer.new_bone()
    layers.active.name = "rig"
    bone("a", 0)
    assert ops.anim.action_new(name="wave") == FIN
    go(10)
    by("rig").bone_set("a", angle=1.0)
    go(0)
    ops.anim.action_set(name="")
    reopen()
    angle = lambda: by("rig").bones[0]["angle"]
    was = shown((1, 3, 10, 20), angle)
    new_keys(**settings)
    layers.active = by("rig")
    assert ops.anim.action_set(name="wave") == FIN
    go(10)
    assert ops.armature.apply_pose_as_rest(keep_animation="1") == FIN
    go(0)
    ops.anim.action_set(name="")
    assert shown((1, 3, 10, 20), angle) == was, (settings, shown((1, 3, 10, 20), angle), was)

# --- A reference made a layer of its own keeps its keyed points; what was set for new keys is set still
for settings in SETTINGS:
    plain()
    new_file("art")
    assert ops.layer.make_reference() == FIN
    layers.active.name = "copy"
    ops.layer.reference_set(edit_points="1")
    for frame, at in ((10, (1.0, .7)), (20, (2.0, .2))):
        go(frame)
        by("copy").set_point(1, at)
    go(0)
    reopen()
    point = lambda: by("copy").shown()[0][1][:2]
    was = shown((5, 10, 15, 20), point)
    new_keys(**settings)
    layers.active = by("copy")
    assert ops.layer.break_reference() == FIN
    assert shown((5, 10, 15, 20), point) == was, (settings, shown((5, 10, 15, 20), point), was)
    go(30)
    by("copy").rotation = 1.0
    go(0)
    made = next(k for k in by("copy").keyframes("rotation") if k["frame"] == 30)
    usual = {"interp": "SMOOTH", "hold": 0, "interval": 1}
    assert all(made[name] != usual[name] for name in settings), made
plain()

# --- Points moved to a layer keyed on other frames show at once as they do after a frame change
new_file("art", "other")
for layer, frame, at in (("art", 10, (-.3, .2)), ("art", 24, (.5, .6)), ("other", 6, (.1, .1)), ("other", 12, (.2, .1))):
    go(frame)
    by(layer).set_point(0, at)
go(15)
layers.active = by("art")
assert ops.mesh.select_all() == FIN and ops.mesh.move_to_layer(target="other") == FIN
moved = [oanim.wm.points_shown(by("other"))]
for frame in (8, 15):
    go(frame)
    moved.append(oanim.wm.points_shown(by("other")))
assert all(abs(a - b) < 1e-5 for p, q in zip(moved[0], moved[2]) for a, b in zip(p, q)), (moved[0], moved[2])
go(0)

# --- A Start set past the End opens as it was saved, the Preview Range's too
new_file("art")
doc.frame_end, doc.frame_start = 50, 100
doc.frame_preview_end, doc.frame_preview_start = 20, 30
ends = lambda: (doc.frame_start, doc.frame_end, doc.frame_preview_start, doc.frame_preview_end)
assert ends() == (100, 50, 30, 20)
reopen()
assert ends() == (100, 50, 30, 20), ends()

# --- A line's stamps as it was before each step of a drag go, those of the line now stay
new_file("art")
layers.active.add_curve([(-1.5 + k * .25, (k % 2) * .8 - .4) for k in range(13)], closed=False)
line = len(layers.active.shapes) - 1


def drawn():
    _oanim.traced_lines_redraw(0)
    assert _oanim.traced_line_stamps(layers.active.id, line)["stamps"]
    return _oanim.traced_line_counts()


for _ in range(3):
    drawn()
one = drawn()["kept_bytes"]
assert one > 0, "nothing kept"
for step in range(60):
    layers.active.set_point(8, (-.5, step * .01))
    counts = drawn()
assert counts["kept_bytes"] < one * 45, (one, counts)
for _ in range(40):
    counts = drawn()
assert 0 < counts["kept_bytes"] < one * 3, (one, counts)
laid = drawn()["laid"]
for _ in range(60):
    counts = drawn()
assert counts["laid"] == laid, "the line as it is now is laid once, however long it is shown"

print("links and keys kept: ok")
