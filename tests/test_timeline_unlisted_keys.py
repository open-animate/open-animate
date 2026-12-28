"""Keys picked in rows no longer listed (another bone or layer picked since, a search typed meanwhile) are let go of before X, a drag
or an operator takes the picked ones: only what is listed goes.

Run with:  OpenAnimate --background --python tests/test_timeline_unlisted_keys.py
"""
import oanim

ops, wm, layers, doc = oanim.ops, oanim.wm, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}


def pick(layer):
    for l in layers.all():
        l.selected = l.id == layer.id
    layers.active = layer


def frames(layer, path):
    return [k["frame"] for k in layer.keyframes(path)]


def names():
    return [r["name"] for r in wm.timeline_row_details(True)]


def rig(both=False):
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.frame_current = True, 0
    assert ops.layer.new_bone() == DONE
    r = layers.active
    for name, x, parent in (("arm", 0, ""), ("hand", 1, "arm")):
        ops.armature.bone_add(name=name, head_x=str(x), head_y="0", tail_x=str(x + 1), tail_y="0", parent=parent)
    for f, a in ((10, .5), (20, -.4)):
        doc.frame_current = f
        r.bone_set("arm", angle=a)
        r.bone_set("hand", angle=a)
    doc.frame_current = 0
    ops.armature.select_none()
    r.select_bone("arm")
    if both:
        r.select_bone("hand", extend=True)
    assert ops.anim.keys_select_all() == DONE
    ops.armature.select_none()
    r.select_bone("hand")
    assert "hand" in names() and "arm" not in names(), names()
    return r


ARM, HAND = 'bones["arm"].angle', 'bones["hand"].angle'

# --- X with another bone picked since: nothing listed is picked, nothing goes ---
r = rig()
assert frames(r, ARM) == [0, 10, 20], frames(r, ARM)
wm.event_simulate("X", area="Timeline")
assert frames(r, ARM) == [0, 10, 20] and frames(r, HAND) == [0, 10, 20], (frames(r, ARM), frames(r, HAND))

# --- A listed key dragged, picked with the other bone's before: it and those listed ---
r = rig(both=True)
row = next(i for i, d in enumerate(wm.timeline_row_details(True)) if d["name"] == "Angle")
assert wm.timeline_key_press(row, 20, to_frame=25)
assert 25 in frames(r, HAND) and frames(r, ARM) == [0, 10, 20], (frames(r, ARM), frames(r, HAND))

# --- A script works on any bone's keys ---
r = rig()
assert ops.anim.keys_offset(frames="3") == DONE
assert frames(r, ARM) == [0, 13, 23] and frames(r, HAND) == [0, 10, 20], (frames(r, ARM), frames(r, HAND))

# --- A pinned bone's keys are always listed ---
r = rig()
assert ops.anim.channel_pin(layer=str(r.id), paths=ARM, pinned="1") == DONE
wm.event_simulate("X", area="Timeline")
assert frames(r, ARM) in ([], [0]), frames(r, ARM)

# --- A search typed while another layer was picked ---
for act in ("delete", "move", "copy"):
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.frame_current = True, 0
    one = layers.active
    assert ops.layer.new() == DONE
    two = layers.active
    for f, x in ((10, .5), (20, 1)):
        doc.frame_current = f
        two.location_x, two.opacity = x, 1 - x / 2
    doc.frame_current = 0
    pick(two)
    assert ops.anim.keys_select_all() == DONE
    pick(one)
    assert ops.anim.timeline_filter(search="posi") == DONE
    pick(two)
    assert "Opacity" not in names() and "Position" in names(), names()
    assert (ops.anim.keys_delete() if act == "delete" else ops.anim.keys_offset(frames="3") if act == "move" else
            ops.anim.keys_copy()) == DONE
    if act == "copy":
        doc.frame_current = 40
        assert ops.anim.keys_paste() == DONE
        assert frames(two, "position")[-1] == 60, frames(two, "position")
    else:
        assert frames(two, "position") != [0, 10, 20], act
    assert frames(two, "opacity") == [0, 10, 20], (act, frames(two, "opacity"))

print("timeline unlisted keys: ok")
