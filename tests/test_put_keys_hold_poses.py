"""Keys an edit puts in by itself (Auto-Freeze Keys, Key Whole Drawing) leave the poses they are put on as they were."""
import json
import math
import os
import tempfile
import zipfile

import oanim

ops, wm = oanim.ops, oanim.wm


def new():
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.auto_key, doc.auto_freeze_keys = True, False
    return doc, oanim.data.layers


def ys(layer):
    return [round(p[1], 5) for p in layer.points]


def poses(doc, frames, get):
    out = {}
    for f in frames:
        doc.frame_current = f
        out[f] = get()
    return out


# --- Auto-Freeze before a Cycle key: the pose held arrives Smooth, not as another Cycle.
doc, layers = new()
ops.layer.new()
l = layers.active
l.key_whole_drawing = False
doc.frame_current = 0
l.add_curve([(0.0, 0.0), (1.0, 0.0)])
for f, x in ((10, 1.0), (20, 0.5), (44, 2.0)):
    doc.frame_current = f
    l.location_x = x
for f, turn in ((15, 10), (30, 20)):
    doc.frame_current = f
    l.rotation = turn
doc.frame_current = 0
l.keyframe_set("position", 44, interp="CYCLE")
doc.auto_freeze_keys = True
was = poses(doc, (10, 15, 20, 30, 44, 60), lambda: round(l.location_x, 4))
doc.frame_current = 25
l.location_x = l.location_x + 0.4
now = poses(doc, (10, 15, 20, 30, 44, 60), lambda: round(l.location_x, 4))
assert was == now, (was, now)
assert [k["interp"] for k in l.keyframes("position") if k["frame"] == 30] == ["SMOOTH"]

# --- Key Whole Drawing with Auto-Freeze: a point moved leaves the others' poses.
doc, layers = new()
ops.layer.new()
l = layers.active
assert l.key_whole_drawing
doc.frame_current = 0
l.add_curve([(0.0, 0.0), (1.0, 0.0), (2.0, 0.0)])
for f, at in ((18, ((0.0, 1.0), (1.0, 1.0), (2.0, -1.0))), (29, ((0.5, -1.0), (1.0, 0.0), (2.0, 1.0)))):
    doc.frame_current = f
    for i, p in enumerate(at):
        l.set_point(i, p)
for f in (6, 9, 13):
    doc.frame_current = f
    l.location_x = f * 0.1
doc.auto_freeze_keys = True
was = poses(doc, (6, 9, 13, 18, 29), lambda: ys(l))
doc.frame_current = 2
l.set_point(1, (1.0, l.points[1][1] + 0.5))
now = poses(doc, (6, 9, 13, 18, 29), lambda: ys(l))
assert max(abs(x - y) for f in was for x, y in zip(was[f], now[f])) < 1e-4, (was, now)

# --- And a pose only another point is moved past (the one edited rests there).
doc, layers = new()
ops.layer.new()
l = layers.active
doc.frame_current = 0
l.add_curve([(0.0, 0.0), (1.0, 0.0), (2.0, 0.0)])
for f, y in ((20, 2.0), (30, -1.0)):
    doc.frame_current = f
    l.set_point(0, (0.0, y))
for f in (6, 10, 14):
    doc.frame_current = f
    l.location_x = f * 0.1
doc.auto_freeze_keys = True
was = poses(doc, (6, 10, 14, 20, 30), lambda: ys(l))
doc.frame_current = 2
l.set_point(2, (2.0, 0.5))
now = poses(doc, (6, 10, 14, 20, 30), lambda: ys(l))
assert max(abs(x - y) for f in was for x, y in zip(was[f], now[f])) < 1e-4, (was, now)

# --- Key Whole Drawing turned on: each point holds what it had on every frame any was keyed.
doc, layers = new()
ops.layer.new()
l = layers.active
l.key_whole_drawing = False
doc.frame_current = 0
l.add_curve([(0.0, 0.0), (1.0, 0.0), (2.0, 0.0)])
for f, i, y in ((30, 0, 1.0), (60, 0, -1.0), (5, 1, 1.0), (12, 1, 0.0), (20, 1, -1.0)):
    doc.frame_current = f
    l.set_point(i, (float(i), y))
doc.frame_current = 0
was = poses(doc, (5, 12, 20, 30, 60), lambda: ys(l))
doc.frame_current = 0
assert ops.anim.key_whole_drawing_set(layer=str(l.id), on="1") == {'FINISHED'}
l = layers.active
now = poses(doc, (5, 12, 20, 30, 60), lambda: ys(l))
assert max(abs(x - y) for f in was for x, y in zip(was[f], now[f])) < 1e-3, (was, now)

# --- Turned on between keys: the frame shown is the one left and reached again, and so after a redo.
doc, layers = new()
doc.auto_freeze_keys = True
ops.layer.new()
l = layers.active
l.key_whole_drawing = False
doc.frame_current = 0
l.add_curve([(0.0, 2.0), (1.0, 2.0), (2.0, 2.0)])
for f in (8, 20, 33):
    doc.frame_current = f
    l.set_point(f % 3, (f % 3 * 1.0, 2 + f * 0.03))
path = os.path.join(tempfile.mkdtemp(), "a.oanim")
doc.frame_current = 15
assert ops.wm.save_copy(filepath=path) == {'FINISHED'}
assert ops.wm.open_mainfile(filepath=path) == {'FINISHED'}
doc, layers = oanim.data.document, oanim.data.layers


def drawing():
    return [x for x in layers.all() if x.type == "VECTOR" and x.point_count == 3][0]


def settled():
    shown = ys(drawing())
    doc.frame_current = 16
    doc.frame_current = 15
    assert ys(drawing()) == shown, (shown, ys(drawing()))


doc.frame_current = 15
assert ops.anim.key_whole_drawing_set(layer=str(drawing().id), on="1") == {'FINISHED'}
settled()
ops.ed.undo()
ops.ed.redo()
settled()

# --- A file from when there was Key Together: an edited filler with a Cycle stays (it plays on past the last key).
doc, layers = new()
ops.layer.new()
l = layers.active
l.name = "lay"
l.add_curve([(0.0, 0.0), (1.0, 0.0)])
folder = tempfile.mkdtemp()
path = os.path.join(folder, "a.oanim")
assert ops.wm.save_mainfile(filepath=path) == {'FINISHED'}


def opened(flags):
    with zipfile.ZipFile(path) as z:
        entries = {n: z.read(n) for n in z.namelist()}
    root = json.loads(entries["document.json"])
    layer = next(x for x in root["document"]["layers"] if x["name"] == "lay")
    layer["opacity_keys"] = [dict(frame=f, value=v, interp="LINEAR") for f, v in ((0, 1.0), (5, 1.0), (10, 0.0), (20, 1.0))]
    layer["opacity_keys"].append(dict(frame=22, value=1.0, interp="CYCLE", cycle_back=22, **flags))
    entries["document.json"] = json.dumps(root).encode()
    out = os.path.join(folder, "b.oanim")
    with zipfile.ZipFile(out, "w") as z:
        for n, b in entries.items():
            z.writestr(n, b)
    assert ops.wm.open_mainfile(filepath=out) == {'FINISHED'}
    layer = next(x for x in oanim.data.layers.all() if x.name == "lay")
    oanim.data.document.frame_current = 32
    return round(layer.opacity, 4), [k["frame"] for k in layer.keyframes("opacity")]


plain, edited = opened({}), opened({"filler_edited": True})
assert plain == edited == (0.0, [0, 5, 10, 20, 22]), (plain, edited)
