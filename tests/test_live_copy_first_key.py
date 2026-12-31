"""A live copy follows its original's place, turn, size and opacity until one of them is keyed on it. That first key leaves the
copy's frame 0 as it was, the original's there: it used to be given what the original showed on the frame keyed. So it is by an
edit, by I and the key button, by keys pasted, inside an action, in a copy of a copy, and with the original posed on frame 0;
and one undo gives everything back.

Run with:  OpenAnimate --background --python tests/test_live_copy_first_key.py
"""

import json

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
DONE = {'FINISHED'}
# Each channel with its first number, the original's on frames 0 and 5, and what the copy is given.
CHANNELS = (("position", "location_x", 0.0, 1.0, 1.5), ("rotation", "rotation", 0.0, 60.0, 80.0),
            ("scale", "scale_x", 1.0, 0.5, 0.8), ("opacity", "opacity", 1.0, 0.2, 0.4))


def pick(name):
    ops.layer.select_none()
    layers.active = layers[name]
    layers[name].selected = True
    return layers[name]


def keys(name, channel):
    """Its keyed frames, none where it isn't animated."""
    try:
        return [k["frame"] for k in layers[name].keyframes(channel)]
    except KeyError:
        return []


def go(frame, mode="POSE"):
    doc.frame_current = frame
    wm.set_edit_mode(mode)


def scene(what, first, second, posed=None, chain=False):
    """Art, `what` going from `first` to `second` (from `posed` on frame 0), and its live copy Copy (`chain`: a copy's)."""
    ops.wm.read_homefile(confirmed="1")
    doc.auto_key = True
    doc.frame_current = 0
    wm.set_edit_mode("EDIT")
    art = layers.active
    art.name = "Art"
    art.add_curve([(0, 0), (0.4, 0), (0.4, 0.4)], closed=True, fill=True)
    setattr(art, what, first)
    if posed is not None:
        go(0)
        setattr(art, what, posed)
    go(5)
    setattr(art, what, second)
    go(0, "EDIT")
    for name in ("Middle", "Copy") if chain else ("Copy",):
        assert ops.layer.make_reference() == DONE
        layers.active.name = name
        pick(name)
    return layers["Copy"]


def shown(what, name="Copy"):
    out = {}
    for mode, frames in (("EDIT", (0,)), ("POSE", (0, 3, 5, 8, 12))):
        for frame in frames:
            go(frame, mode)
            out[mode, frame] = getattr(layers[name], what)
    return out


def near(a, b):
    return abs(a - b) < 1e-4


def kept(what, before, frame, value, about):
    """Frame 0 as it was in Edit and in Pose, `value` on the frame keyed."""
    now = shown(what)
    for mode in ("EDIT", "POSE"):
        assert near(now[mode, 0], before[mode, 0]), (about, mode, "frame 0", before[mode, 0], "->", now[mode, 0])
    assert near(now["POSE", frame], value), (about, now)
    go(frame)


def edit(channel, what, value):
    setattr(layers["Copy"], what, value)
    return value


def insert(channel, what, value):
    was = getattr(layers["Copy"], what)
    layers["Copy"].keyframe_insert(channel)
    return was


def step():
    """An undo step."""
    assert ops.layer.select_none() == DONE
    pick("Copy")


for posed in (False, True):
    for chain in (False, True):
        for channel, what, first, second, value in CHANNELS:
            for how in (edit, insert):
                for frame in (8, 3):
                    about = (what, how.__name__, "on", frame, "posed" if posed else "", "a copy's copy" if chain else "")
                    copy = scene(what, first, second, (first + second) * 0.25 if posed else None, chain)
                    before, art = shown(what), shown(what, "Art")
                    assert before == art, about
                    go(frame)
                    step()
                    put = how(channel, what, value)
                    step()
                    kept(what, before, frame, put, about)
                    assert len(keys("Copy", channel)) >= 2, (about, keys("Copy", channel))
                    assert shown(what, "Art") == art, (about, "the original is as it was")

# --- One undo gives it all back, and the copy follows again
copy = scene("location_x", 0.0, 1.0)
before = shown("location_x")
go(8)
step()
copy.location_x = 1.5
assert ops.layer.select_none() == DONE and len(keys("Copy", "position")) == 2
kept("location_x", before, 8, 1.5, "moved")
assert ops.ed.undo() == DONE and not keys("Copy", "position"), "one undo"
assert shown("location_x") == before and keys("Art", "position") == [0, 5]
assert ops.ed.redo() == DONE
kept("location_x", before, 8, 1.5, "moved again")

# --- The key button and I
for run in (lambda: ops.anim.keyframe_insert(), lambda: ops.anim.keyframe_toggle(paths="position")):
    copy = scene("location_x", 0.0, 1.0)
    before = shown("location_x")
    go(3)
    step()
    was = copy.location_x
    assert run() == DONE and keys("Copy", "position"), keys("Copy", "position")
    kept("location_x", before, 3, was, "a key put")

# --- Keys pasted on it
copy = scene("location_x", 0.0, 1.0)
ops.layer.new()
other = layers.active
other.name = "Other"
for frame, x in ((0, 0.0), (10, 0.6), (20, 0.9)):
    go(frame)
    other.location_x = x
go(1)
assert ops.anim.keys_deselect_all() == DONE
assert ops.anim.keys_select(frame_start="10", frame_end="20", layers=str(other.id)) == DONE
assert ops.anim.keys_copy() == DONE
before = shown("location_x")
go(8)
step()
assert ops.anim.keys_paste() == DONE
assert keys("Copy", "position") == [0, 8, 18], keys("Copy", "position")
kept("location_x", before, 8, 0.6, "pasted")

# --- Inside an action the copy's frame 0 there is what it showed at rest
ops.wm.read_homefile(confirmed="1")
doc.auto_key = True
doc.frame_current = 0
wm.set_edit_mode("EDIT")
assert ops.layer.new_bone() == DONE
rig = layers.active
rig.name = "Rig"
assert ops.armature.bone_add(name="B", head_x="0", head_y="0", tail_x="0", tail_y="1") == DONE
ops.layer.new()
layers.active.name = "Art"
layers["Art"].add_curve([(0, 0), (0.4, 0), (0.4, 0.4)], closed=True, fill=True)
if layers["Art"].parent is None:
    assert ops.layer.move_to_group(group=str(rig.id)) == DONE
assert ops.layer.make_reference() == DONE
layers.active.name = "Copy"
pick("Rig")
assert ops.anim.action_new(name="Wave") == DONE
for frame, x in ((5, 1.0),):
    go(frame)
    layers["Art"].location_x = x
go(3)
before = {f: (go(f), layers["Copy"].location_x)[1] for f in (0, 5)}
assert near(before[5], 1.0) and near(before[0], 0.0), before
go(8)
layers["Copy"].location_x = 1.5
after = {f: (go(f), layers["Copy"].location_x)[1] for f in (0, 8)}
assert near(after[0], 0.0) and near(after[8], 1.5), after

# --- Two changes before anything is recorded, and a change on frame 0 itself: that one is what it was given
copy = scene("location_x", 0.0, 1.0)
before = shown("location_x")
go(8)
copy.location_x = 1.2
assert near(copy.location_x, 1.2)
copy.location_x = 1.5
kept("location_x", before, 8, 1.5, "twice")
go(0, "EDIT")
copy.location_x = 0.3
assert near(shown("location_x")["EDIT", 0], 0.3)

# --- Its other channels go on following
copy = scene("location_x", 0.0, 1.0)
go(8)
copy.location_x = 1.5
go(0, "EDIT")
layers["Art"].rotation = 30.0
go(8)
assert near(copy.rotation, 30.0) and not keys("Copy", "rotation")

# --- With Auto Keying off nothing is keyed: it is the copy's own on every frame, as it was given
copy = scene("location_x", 0.0, 1.0)
go(8)
doc.auto_key = False
copy.location_x = 1.5
now = shown("location_x")
assert not keys("Copy", "position") and all(near(v, 1.5) for v in now.values()), now
# (Keyed later, it starts from there.)
doc.auto_key = True
go(8)
copy.location_x = 2.0
now = shown("location_x")
assert near(now["POSE", 8], 2.0) and near(now["EDIT", 0], 1.5), now


# (And from there too where that is what the original shows now.)
copy = scene("location_x", 0.0, 1.0)
go(8)
doc.auto_key = False
for x in (1.5, 1.0):
    copy.location_x = x
    step()
doc.auto_key = True
copy.keyframe_insert("position")
step()
now = shown("location_x")
assert keys("Copy", "position") and all(near(v, 1.0) for v in now.values()), now

# --- Linked both ways with another layer's, either way round and wherever the playhead is, both show the same: the copy rests
# where its original does on frame 0, not where it shows as they are linked

def linked(channel, component, number, first, second, chain, copy_reads, frame):
    copy = scene(number, first, second, chain=chain)
    go(0, "EDIT")
    assert ops.layer.new() == DONE
    layers.active.name = "Other"
    other = layers["Other"]
    other.add_curve([(1.0, 1.0), (1.2, 1.0), (1.2, 1.2)], closed=True, fill=True)
    setattr(other, number, 0.9)
    go(5)
    setattr(other, number, 0.6)
    go(frame, "EDIT" if frame == 0 else "POSE")
    copy = layers["Copy"]
    target, source = (copy, other) if copy_reads else (other, copy)
    on = dict(layer=str(target.id), path=channel, component=str(component))
    assert ops.anim.driver_add(vars=json.dumps([{"name": "v", "layer": source.id, "path": channel, "component": component}]),
                               expression="v", **on) == DONE
    assert ops.anim.driver_two_way(on="1", **on) == DONE, (channel, frame)
    seen = []
    for f in (0, 3, 5, 8):
        go(f)
        seen += [round(getattr(layers["Copy"], number), 4), round(getattr(layers["Other"], number), 4)]
    return seen


for (channel, number, first, second, _), component in zip(CHANNELS, (0, -1, 0, -1)):
    for chain in (False, True):
        for copy_reads in (True, False):
            on_0 = linked(channel, component, number, first, second, chain, copy_reads, 0)
            for frame in (3, 8):
                now = linked(channel, component, number, first, second, chain, copy_reads, frame)
                assert all(near(a, b) for a, b in zip(now, on_0)), (channel, chain, copy_reads, frame, now, on_0)

# --- And with the original posed on frame 0, the other one keyed after: both still show the same, the pose there kept
for chain in (False, True):
    for frame in (0, 8):
        copy = scene("rotation", 0.0, 60.0, posed=20.0, chain=chain)
        go(0, "EDIT")
        assert ops.layer.new() == DONE
        layers.active.name = "Other"
        layers["Other"].add_curve([(1.0, 1.0), (1.2, 1.0), (1.2, 1.2)], closed=True, fill=True)
        go(frame)
        on = dict(layer=str(layers["Other"].id), path="rotation", component="-1")
        assert ops.anim.driver_add(vars=json.dumps([{"name": "v", "layer": layers["Copy"].id, "path": "rotation", "component": -1}]),
                                   expression="v", **on) == DONE
        assert ops.anim.driver_two_way(on="1", **on) == DONE
        for turn in (60.0, 90.0):
            go(8)
            layers["Other"].rotation = turn
            step()
            copy, other = shown("rotation"), shown("rotation", "Other")
            assert all(near(copy[f], other[f]) for f in copy), (chain, frame, turn, copy, other)
            assert near(copy["EDIT", 0], 0.0) and near(copy["POSE", 0], 20.0) and near(copy["POSE", 8], turn), (chain, frame, copy)

# --- Keys pasted on the other one, linked before either has any: they go to the copy, whose pose on frame 0 is still the original's
for chain in (False, True):
    for frame in (8, 3):
        copy = scene("rotation", 0.0, 60.0, posed=20.0, chain=chain)
        go(0, "EDIT")
        for name, turns in (("Third", ((0, 0.0), (10, 90.0), (20, 45.0))), ("Other", ())):
            assert ops.layer.new() == DONE
            layers.active.name = name
            layers[name].add_curve([(1.0, 1.0), (1.2, 1.0), (1.2, 1.2)], closed=True, fill=True)
            for at, turn in turns:
                go(at, "POSE" if at else "EDIT")
                layers[name].rotation = turn
        on = dict(layer=str(layers["Other"].id), path="rotation", component="-1")
        assert ops.anim.driver_add(vars=json.dumps([{"name": "v", "layer": layers["Copy"].id, "path": "rotation", "component": -1}]),
                                   expression="v", **on) == DONE
        assert ops.anim.driver_two_way(on="1", **on) == DONE
        go(1)
        before = shown("rotation")
        pick("Third")
        assert ops.anim.keys_deselect_all() == DONE
        assert ops.anim.keys_select(frame_start="10", frame_end="20", layers=str(layers["Third"].id)) == DONE
        assert ops.anim.keys_copy() == DONE
        pick("Other")
        go(frame)
        assert ops.anim.keys_paste() == DONE
        assert keys("Copy", "rotation") == [0, frame, frame + 10] and not keys("Other", "rotation"), (chain, frame, keys("Copy", "rotation"))
        kept("rotation", before, frame, 90.0, ("pasted on the other one", chain))
        copy, other = shown("rotation"), shown("rotation", "Other")
        assert all(near(copy[f], other[f]) for f in copy), (chain, frame, copy, other)

print("live copy first key: ok")
