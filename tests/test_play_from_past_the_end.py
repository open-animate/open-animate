"""Playing from outside the range with looping on begins at its start (at its end backwards), and A in a locked timeline takes
only the keys listed.

Run with:  OpenAnimate --background --python tests/test_play_from_past_the_end.py
"""
import oanim

ops, doc = oanim.ops, oanim.data.document

# --- Played from past the end: the start, not wherever the frames past it wrap round to --------------------------------
doc.frame_start, doc.frame_end = 5, 40
for frame in (41, 50, 77, 300):
    doc.frame_current = frame
    for frames in (1, 3):
        assert oanim.wm.playback_next(frames) == (5, False), (frame, frames, oanim.wm.playback_next(frames))
    assert oanim.wm.playback_next(1, loop=False) == (40, True), "with no looping it stops at the end"
for frame in (1, 4):
    doc.frame_current = frame
    assert oanim.wm.playback_next(1) == (5, False)
    assert oanim.wm.playback_next(1, reverse=True) == (40, False), (frame, "backwards, the end")
doc.frame_current = 39
assert oanim.wm.playback_next(3) == (6, False), "past the end while it plays it goes round, no frame lost"
doc.frame_current = 6
assert oanim.wm.playback_next(3, reverse=True) == (39, False)

# --- A with the padlock on: only the bones listed --------------------------------------------------------------------
doc.frame_start, doc.frame_end = 1, 100
doc.frame_current = 0
ops.layer.new_bone()
rig = oanim.data.layers.active
NAMES = ("arm", "leg", "tail")
for i, name in enumerate(NAMES):
    ops.armature.bone_add(name=name, head_x=str(2 * i), head_y="0", tail_x=str(2 * i + 1), tail_y="0")
doc.frame_current = 10
for name in NAMES:
    rig.bone_set(name, angle=0.5)
assert ops.anim.keyframe_insert() == {"FINISHED"}
doc.timeline_only_selected = True


def left_after_a_then_x(lock, picked):
    """The bones that still have a key on frame 10 once A and Delete were pressed over the timeline."""
    ops.armature.select_none()
    for name in picked:
        rig.select_bone(name, extend=True)
    ops.anim.timeline_lock(lock=lock)
    ops.anim.keys_deselect_all()
    oanim.wm.event_simulate("A", area="Timeline")
    oanim.wm.event_simulate("X", area="Timeline")
    left = [n for n in NAMES if any(k["frame"] == 10 for k in rig.keyframes('bones["%s"].angle' % n))]
    if left != list(NAMES):
        assert ops.ed.undo() == {"FINISHED"}
    ops.anim.timeline_lock(lock="0")
    return left


assert left_after_a_then_x("0", ["leg"]) == ["arm", "tail"], "the padlock off"
assert left_after_a_then_x("1", ["leg"]) == ["arm", "tail"], "the padlock on: the others have no row"
assert left_after_a_then_x("1", ["leg", "tail"]) == ["arm"]
assert left_after_a_then_x("1", []) == [], "with none picked every bone has its row"
# --- The padlock on: the Summary and the rig's name row stand for the bones listed too, and keys no row lists are let go of
wm = oanim.wm


def row(name):
    details = wm.timeline_row_details(as_shown=True)
    return next((i for i, r in enumerate(details) if r["name"] == name), -1), details


def left_after(press, picked, then=None):
    """The bones that still have a key on frame 10 after `press` over the locked timeline (with `then` picked after it) and
    Delete."""
    ops.armature.select_none()
    for name in picked:
        rig.select_bone(name, extend=True)
    ops.anim.timeline_lock(lock="1")
    ops.anim.keys_deselect_all()
    press()
    if then is not None:
        ops.armature.select_none()
        rig.select_bone(then)
    wm.event_simulate("X", area="Timeline")
    left = [n for n in NAMES if any(k["frame"] == 10 for k in rig.keyframes('bones["%s"].angle' % n))]
    if left != list(NAMES):
        assert ops.ed.undo() == {"FINISHED"}
    ops.anim.timeline_lock(lock="0")
    return left


def press_row(name, folded=False):
    at, details = row(name)
    if folded:
        assert wm.timeline_row_fold(at, False)
        at, details = row(name)
    assert at >= 0, (name, details)
    assert wm.timeline_key_press(at, 10), (name, details[at])


assert left_after(lambda: press_row("Summary"), ["leg"]) == ["arm", "tail"], "a key of the Summary's"
assert left_after(lambda: press_row("Summary"), []) == [], "with no bone picked it stands for all of them"
assert left_after(lambda: press_row(rig.name, folded=True), ["leg"]) == ["arm", "tail"], "the rig's own row, folded"
pick_all = lambda: wm.event_simulate("A", area="Timeline")
assert left_after(pick_all, [], then="leg") == ["arm", "tail"], "picked with every bone listed, then one bone picked"
# What they show too: a frame only an unlisted bone has a key on isn't there. And a rig locked keeps its rows with a bone
# picked that has no keys.
ops.anim.timeline_lock(lock="0")
doc.frame_current = 0
ops.layer.new_bone()
rig = oanim.data.layers.active
for i, name in enumerate(("near", "far", "still")):
    ops.armature.bone_add(name=name, head_x=str(2 * i), head_y="0", tail_x=str(2 * i + 1), tail_y="0")
for name, frame in (("near", 10), ("far", 20)):
    doc.frame_current = frame
    rig.bone_set(name, angle=0.5)
    rig.keyframe_insert('bones["%s"].angle' % name)
ops.armature.select_none()
rig.select_bone("near")
ops.anim.timeline_lock(lock="1")
at, details = row("Summary")
assert 10 in details[at]["frames"] and 20 not in details[at]["frames"], details
ops.armature.select_none()
rig.select_bone("still")
assert row("Summary")[0] >= 0 and row(rig.name)[0] >= 0, row("Summary")[1]
ops.anim.timeline_lock(lock="0")

print("Play from past the end and the padlock: passed")
