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

# --- A channel pinned, its layer not picked: only that channel is listed, so only its keys are taken -------------------------------
FIN = {"FINISHED"}
layers, wm = oanim.data.layers, oanim.wm


def pinned_scene(pinned, lock):
    """A drawing and a rig keyed on 10 and 20 with one channel of `pinned` pinned, another drawing picked."""
    ops.wm.read_homefile(confirmed="1")
    doc.auto_key, doc.frame_current = True, 0
    art = layers.active
    art.name = "Art"
    ops.layer.new()
    other = layers.active
    other.name = "Other"
    ops.layer.new_bone()
    rig = layers.active
    rig.name = "Rig"
    for i, name in enumerate(("arm", "leg")):
        ops.armature.bone_add(name=name, head_x=str(2 * i), head_y="0", tail_x=str(2 * i + 1), tail_y="0", parent="")
    for frame in (10, 20):
        doc.frame_current = frame
        for l in (art, other, rig):
            l.location_x, l.rotation = frame * 0.05, frame * 0.02
        for name in ("arm", "leg"):
            rig.bone_set(name, angle=frame * 0.02)
    assert ops.anim.keyframe_insert() == FIN
    # Where only a channel with no row has a key: the Summary has none there.
    doc.frame_current = 44
    art.location_x = rig.location_x = 3
    doc.frame_current = 20
    doc.timeline_only_selected = True
    ops.armature.select_none()
    owner = art if pinned == "rotation" else rig
    assert ops.anim.channel_pin(paths=pinned, layer=str(owner.id), pinned="1") == FIN
    for l in layers.all():
        l.selected = l.id == other.id
    layers.active = other
    if lock:
        assert ops.anim.timeline_lock(lock="1") == FIN
    return art, other, rig


def frames_of(layer, path):
    return [k["frame"] for k in layer.keyframes(path) if k["frame"]]


for lock in (False, True):
    for pinned in ("rotation", 'bones["arm"].angle'):
        for how in ("A", "the Summary's key", "all picked before"):
            art, other, rig = pinned_scene(pinned, lock)
            owner = art if pinned == "rotation" else rig
            summary = next(r for r in wm.timeline_row_details(False) if r["summary"])
            assert [f for f in summary["frames"] if f] == [10, 20], (pinned, summary)
            if how == "A":
                wm.event_simulate("A", area="Timeline")
            elif how == "the Summary's key":
                wm.timeline_key_press(0, 10)
            else:
                doc.timeline_only_selected = False
                ops.anim.keys_select_all()
                doc.timeline_only_selected = True
            wm.event_simulate("X", area="Timeline")
            want = [20] if how == "the Summary's key" else []
            assert frames_of(owner, pinned) == want and frames_of(other, "rotation") == want, (lock, pinned, how)
            for path in ("position", "rotation") + (('bones["arm"].angle', 'bones["leg"].angle') if owner == rig else ()):
                if path != pinned:
                    assert frames_of(owner, path) == [10, 20] + [44] * (path == "position"), (lock, pinned, how, path, "has no row")

# Its rig picked, no bone of it: the pinned bone's row is listed, so A takes its keys, and not the other bone's.
art, other, rig = pinned_scene('bones["arm"].angle', False)
other.selected, rig.selected, layers.active = False, True, rig
wm.event_simulate("A", area="Timeline")
wm.event_simulate("X", area="Timeline")
assert (frames_of(rig, 'bones["arm"].angle'), frames_of(rig, 'bones["leg"].angle')) == ([], [10, 20])

print("Play from past the end and the padlock: passed")
