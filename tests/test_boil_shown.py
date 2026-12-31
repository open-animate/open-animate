"""Boil (BrushSettings' boil_*): a line's stamps laid another way every few frames, on keys or while it moves, though nothing
else about it changes. Frame 0 as it plays, with its pose, is in the step it is in at rest; a live copy boils as what it
copies; and what is shown and rendered follows the step (SceneRenderer keeps what it drew of a drawing until that changes),
for a line that stands still, for one masked by it, and for a paper after the document's size changes.

Run with:  OpenAnimate --background --python tests/test_boil_shown.py   (its pictures in a window)
"""

import json
import math
import os
import shutil
import tempfile
import zipfile

import oanim
from oanim import _oanim

wm, ops, doc = oanim.wm, oanim.ops, oanim.data.document
W, H = 480, 270


class Push(oanim.types.Operator):
    """An undo step of what Python set."""
    idname = "test.push"
    label = "Push"

    def execute(self, context):
        oanim.data.layers.active.name = oanim.data.layers.active.name
        return {"FINISHED"}


oanim.utils.register_class(Push)


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def line(mode, y=0.0, pen="Ink", **settings):
    """A new vector layer with one line across, its stamps set apart and jittered."""
    doc.frame_current = 0
    assert ops.layer.new() == {"FINISHED"}
    assert ops.draw.preset_load(name=pen) == {"FINISHED"}
    ps = 2.0 / doc.height
    wm.set_draw(line_color=(0.0, 0.0, 0.0, 1.0), weld=False, trim=False, fill=False)
    for k, v in {"jitter": 0.5, "spacing": 0.5, "drawSize": 0.1, "boilMode": mode, "boilEvery": 2, **settings}.items():
        tool(k, v)
    rows = ";".join("%r,%r,1.0,%r,0.0,0.0" % (-0.8 + 0.04 * i, y, 0.012 * i) for i in range(41))
    assert ops.draw.stroke(samples=rows, pixel=ps) == {"FINISHED"}
    return oanim.data.layers.active


def look(layer, frame):
    doc.frame_current = frame
    return [[round(v, 5) for v in d] for d in _oanim.traced_line_stamps(layer.id, 0)["dabs"]]


# --- Frame 0 with its pose is in the step frame 0 is in ------------------------------------------------------------------
for mode, same in ((1, (0, 1)), (2, (0, 1, 2, 3))):
    ops.wm.read_homefile(confirmed="1")
    doc.auto_key = True
    a = line(mode)
    wm.set_edit_mode("POSE")
    a.location_x = 0.1
    ops.test.push()
    doc.frame_current = 4
    a.location_x = 0.3
    ops.test.push()
    doc.frame_current = 0
    wm.set_edit_mode("POSE")
    first = look(a, 0)
    assert len(first) > 20
    for f in same[1:]:
        assert look(a, f) == first, (mode, f)
    assert look(a, 4) != first, "another look at the next step"

# --- Only While Moving goes on through a loop, still where the loop is ---------------------------------------------------
for keys, looks in (({5: 0.2, 10: 0.0}, set(range(2, 31, 2))), ({10: 0.4}, set(range(2, 31, 2))),
                    ({4: 0.3, 10: 0.3}, {2, 4, 10, 12, 14, 20, 22, 24, 30}), ({10: 0.0}, set())):
    ops.wm.read_homefile(confirmed="1")
    doc.auto_key = True
    a = line(3)
    for f, y in keys.items():
        doc.frame_current = f
        a.location_y = y
        a.keyframe_insert("position")
        ops.test.push()
    a.keyframe_set("position", 10, interp="CYCLE", cycle_back=10)
    ops.test.push()
    turns = [[d[8] for d in look(a, f)] for f in range(1, 31)]
    assert {f for f in range(2, 31) if turns[f - 1] != turns[f - 2]} == looks, (
        keys, [f for f in range(2, 31) if turns[f - 1] != turns[f - 2]])

# --- And still wherever the line is: between Step keys, through a Hold, after a loop that holds up to the next key, past one of
# --- a single frame, and while a frame-by-frame drawing lasts
for name, keys, setting, looks in (
        ("Step keys", {1: 0.0, 9: 0.2, 13: 0.2, 21: 0.0}, dict(interp="STEP"), {9, 21}),
        ("Hold", {1: 0.0, 9: 0.2, 13: 0.2, 21: 0.0}, dict(interp="LINEAR", hold=6), {8, 20}),
        ("a loop that holds, then a key", {4: 0.3, 10: 0.3, 24: 0.1}, dict(interp="CYCLE", cycle_back=6), {2, 4, 24}),
        ("a loop between equal keys", {8: 0.1, 15: 0.1}, dict(interp="CYCLE", cycle_back=7), {2, 4, 6, 8}),
        ("a loop of one frame", {4: 0.3, 10: 0.1}, dict(interp="CYCLE", cycle_back=1), {2, 4, 6, 8})):
    ops.wm.read_homefile(confirmed="1")
    doc.auto_key = True
    a = line(3)
    for f, y in keys.items():
        doc.frame_current = f
        a.location_y = y
        a.keyframe_insert("position")
        ops.test.push()
    for f in keys if setting["interp"] != "CYCLE" else (sorted(keys)[1],):
        a.keyframe_set("position", f, **setting)
    ops.test.push()
    places = {}
    for f in range(1, 31):
        doc.frame_current = f
        places[f] = round(a.location_y, 5)
    moves = {f for f in range(2, 31) if abs(places[f] - places[f - 1]) > 1e-4}
    turns = {f: [d[8] for d in look(a, f)] for f in range(1, 31)}
    new = {f for f in range(2, 31) if turns[f] != turns[f - 1]}
    assert new == looks and new <= moves, (name, "new looks on", sorted(new), "it moves on", sorted(moves))



def without_handles(name):
    """The layer `name` in the file as one saved before path keys had handles beside their control points."""
    def bare(value):
        for v in value.values() if isinstance(value, dict) else value if isinstance(value, list) else ():
            bare(v)
        if isinstance(value, dict):
            for gone in ("path_handles", "path_in", "path_out"):
                value.pop(gone, None)

    folder = tempfile.mkdtemp(prefix="oanim_boil_shown_")
    path, older = os.path.join(folder, "a.oanim"), os.path.join(folder, "b.oanim")
    assert ops.wm.save_copy(filepath=path) == {"FINISHED"}
    with zipfile.ZipFile(path) as had, zipfile.ZipFile(older, "w") as z:
        for item in had.namelist():
            data = had.read(item)
            if item == "document.json":
                saved = json.loads(data)
                assert "path_controls" in json.dumps(saved) and "path_handles" in json.dumps(saved)
                bare(saved)
                data = json.dumps(saved)
            z.writestr(item, data)
    assert ops.wm.open_mainfile(filepath=older, confirmed="1") == {"FINISHED"}
    shutil.rmtree(folder, ignore_errors=True)
    layer = oanim.data.layers[name]
    keys = layer.keyframes("position")
    assert keys[-1]["path_controls"] and all(k["path_handles"] == "AUTO" for k in keys), keys
    return layer


# --- It goes on too along a path that leaves a place and comes back to it: by a handle pulled out, by a control point, by one
# between keys with no handles of their own (an older file's)
for by in ("handle", "control", "control alone"):
    ops.wm.read_homefile(confirmed="1")
    doc.auto_key = True
    a = line(3)
    for f in (1, 11):
        doc.frame_current = f
        a.keyframe_insert("position")
        ops.test.push()
    if by == "handle":
        assert ops.anim.motion_path_handle(layer=str(a.id), frame="1", side="OUT", x="0.2", y="0.6") == {"FINISHED"}
    else:
        assert ops.anim.motion_path_control_add(layer=str(a.id), frame="6") == {"FINISHED"}
        assert ops.anim.motion_path_control_move(layer=str(a.id), frame="11", index="0", x="0.1", y="0.5") == {"FINISHED"}
    if by == "control alone":
        a = without_handles(a.name)
    turns, places = {}, {}
    for f in range(1, 21):
        doc.frame_current = f
        places[f] = (a.location_x, a.location_y)
        turns[f] = [d[8] for d in look(a, f)]
    moves = {f for f in range(2, 21) if math.dist(places[f], places[f - 1]) > 1e-4}
    new = {f for f in range(2, 21) if turns[f] != turns[f - 1]}
    assert moves == set(range(2, 12)) and new == {2, 4, 6, 8, 10}, (by, "new looks on", sorted(new), "it moves on", sorted(moves))

# --- A live copy boils as its original -----------------------------------------------------------------------------------
for mode in (2, 3):
    ops.wm.read_homefile(confirmed="1")
    doc.auto_key = True
    a = line(mode)
    end = len(a.points) - 1
    for f, by in ((0, 0.0), (4, 0.1), (8, 0.1), (12, 0.2)):
        doc.frame_current = f
        x, y = a.points[end][0], a.points[end][1]
        a.set_point(end, (x, y + by))
        ops.test.push()
    doc.frame_current = 0
    had = {l.id for l in oanim.data.layers.all()}
    assert ops.layer.make_reference() == {"FINISHED"}
    copy = next(l for l in oanim.data.layers.all() if l.id not in had)
    looks = [look(a, f) for f in range(16)]
    assert looks[1] != looks[5], "it boils"
    for f in range(16):
        assert look(copy, f) == looks[f], ("a live copy's step", mode, f)

# --- One whose bones move it: its live copy too, though neither has keys of its own ---------------------------------------
ops.wm.read_homefile(confirmed="1")
doc.auto_key = True
assert ops.layer.new_bone() == {"FINISHED"}
rig = oanim.data.layers.active.id
assert ops.armature.bone_add(name="Arm", head_x="-1", head_y="0", tail_x="1", tail_y="0", parent="") == {"FINISHED"}
a = line(2)
ops.layer.move_to_group(group=str(rig))
ops.layer.parent_bone_set(bone="Arm")
assert a.parent_bone == "Arm", a.parent_bone
source = a.id


def by_id(i):
    return next(l for l in oanim.data.layers.all() if l.id == i)


had = {l.id for l in oanim.data.layers.all()}
assert ops.layer.make_reference() == {"FINISHED"}
copy = next(l.id for l in oanim.data.layers.all() if l.id not in had)
assert ops.layer.move_to_group(group="0") == {"FINISHED"}
for f, angle in ((0, 0.0), (6, 0.3)):
    doc.frame_current = f
    by_id(rig).bone_set("Arm", angle=angle)
    ops.test.push()
before, after = look(by_id(source), 1), look(by_id(source), 7)
assert [d[8] for d in before] != [d[8] for d in after], "it boils"
for f in range(9):
    assert look(by_id(copy), f) == look(by_id(source), f), ("a live copy out of the bones", f)

# --- What is shown and rendered ------------------------------------------------------------------------------------------
if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("test_boil_shown: OK (its pictures in a window)")
    raise SystemExit(0)


def drawn(fresh, final=False, size=(W, H)):
    data = _oanim.render_kept(size[0], size[1], size[1] / 2.0, 0.0, 0.0, fresh=fresh, final=final)[0]
    return bytes(data)


def off(a, b):
    return sum(1 for i in range(0, len(a), 4) if any(abs(a[i + k] - b[i + k]) > 8 for k in range(4)))


# A line that stands still and a layer masked by it: as drawn afresh on every frame, by themselves and among more layers than
# are drawn one by one (runs of those that stay as they are are kept as a picture each).
for case, more in (("alone", 0), ("alone", 9), ("mask", 0), ("mask", 9), ("shape mask", 9)):
    ops.wm.read_homefile(confirmed="1")
    for i in range(more):
        line(0, y=-0.9 + 0.05 * i, drawSize=0.02, jitter=0.0)
    a = line(1)
    a.name = "a"
    if "mask" in case:
        a.visible = False
        b = line(0, drawSize=0.3, jitter=0.0, spacing=0.1)
        assert ops.mask.add(sources="a", mode="ADD", kind="SHAPE" if "shape" in case else "ALPHA") == {"FINISHED"}
    for i in range(more):
        line(0, y=0.9 - 0.05 * i, drawSize=0.02, jitter=0.0)
    ops.test.push()
    pictures = []
    for final in (False, True):
        for f in (1, 2, 3, 5, 6, 7, 3, 8):
            doc.frame_current = f
            kept = drawn(False, final)
            assert off(kept, drawn(True, final)) == 0, ("shown as it was on another frame", case, more, final, f)
            pictures.append(kept)
    assert off(pictures[0], pictures[2]) > 100, ("it boils", case, more)

# A paper is laid from the document's corner, at its pixels: another size lays it anew.
ops.wm.read_homefile(confirmed="1")
doc.width, doc.height = 1920, 1080
line(0, pen="6B Pencil", jitter=0.0, spacing=0.05)
ops.test.push()
for size in ((1920, 1080), (1080, 1080), (1500, 1080)):
    doc.width, doc.height = size
    ops.test.push()
    assert off(drawn(False, True, size), drawn(True, True, size)) == 0, ("the paper of another size", size)

print("test_boil_shown: OK")
