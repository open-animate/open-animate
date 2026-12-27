"""Files saved while Key Together was in the app hold its filler keys (put in to hold a channel while another of its
layers was keyed). Opening one lets them go wherever the channel plays the same without them, in actions too, and keeps
the rest as the channel's own keys: nothing moves. The Key Together setting itself is gone.

Run with:  OpenAnimate --background --python tests/test_old_key_together_files.py
"""

import json
import os
import tempfile
import zipfile

import oanim

doc = oanim.data.document
layers = oanim.data.layers
ops = oanim.ops
doc.auto_key = True
doc.auto_freeze_keys = False

ops.layer.new()
lay = layers.active
lay.name = "lay"
lay.key_whole_drawing = False
lay.add_curve([(0.0, 0.0), (1.0, 0.0)])
lay.location_x = 0.5
doc.frame_current = 10
lay.location_x = 1.0
doc.frame_current = 40
lay.location_x = 4.0
doc.frame_current = 0
assert not hasattr(lay, "key_together")
lay.keyframe_insert("opacity", 0)
lay.keyframe_insert("rotation", 0)
doc.frame_current = 0
folder = tempfile.mkdtemp()
path = os.path.join(folder, "old.oanim")
assert ops.wm.save_mainfile(filepath=path) == {'FINISHED'}


def edit(change):
    """The file with `change` made to its layer, as an older app would have saved it."""
    with zipfile.ZipFile(path) as z:
        entries = {n: z.read(n) for n in z.namelist()}
    root = json.loads(entries["document.json"])
    change(next(l for l in root["document"]["layers"] if l["name"] == "lay"))
    entries["document.json"] = json.dumps(root).encode()
    out = os.path.join(folder, "changed.oanim")
    with zipfile.ZipFile(out, "w") as z:
        for n, b in entries.items():
            z.writestr(n, b)
    assert ops.wm.open_mainfile(filepath=out) == {'FINISHED'}
    return next(l for l in oanim.data.layers.all() if l.name == "lay")


def key(frame, value, **flags):
    return dict({"frame": frame, "value": value, "interp": "SMOOTH"}, **flags)


def played(l, get):
    d = oanim.data.document
    out = []
    for f in range(0, 51):
        d.frame_current = f
        out.append(round(get(l), 5))
    d.frame_current = 0
    return out


def frames(l, path):
    try:
        return [k["frame"] for k in l.keyframes(path)]
    except KeyError:
        return []


plain = played(edit(lambda l: None), lambda l: l.location_x)


def old(l):
    l["key_together"] = True
    l["key_together_action"] = ""
    # Inside the move's own motion (off its curve: it was worked out without), and after its last own key.
    l["position_keys"] += [key(25, [9.0, 9.0], filler=True, filler_inside=True), key(45, [9.0, 9.0], filler=True)]
    l["position_keys"].sort(key=lambda k: k["frame"])
    # Never animated but for them: the turn held where it was.
    l["rotation"] = 0.25
    l["rotation_keys"] = [key(0, 0.25, filler=True), key(10, 0.25, filler=True), key(40, 0.25, filler=True)]
    # One that shapes the motion (the channel waits there before its own key), and an edited one that shapes nothing.
    l["opacity_keys"] = [key(0, 1.0), key(5, 1.0, filler_edited=True), key(10, 1.0, filler=True), key(40, 0.2)]
    for k in l["opacity_keys"]:
        k["interp"] = "LINEAR"


lay = edit(old)
assert frames(lay, "position") == [0, 10, 40], ("the fillers that never played went", lay.keyframes("position"))
assert played(lay, lambda l: l.location_x) == plain, "and the move is as it was"
assert frames(lay, "rotation") == [], ("never animated but for them", lay.keyframes("rotation"))
assert set(played(lay, lambda l: l.rotation)) == {0.25}, "its turn kept"
assert frames(lay, "opacity") == [0, 10, 40], ("the one it waits on stays, its own", lay.keyframes("opacity"))
o = played(lay, lambda l: l.opacity)
assert o[10] == 1.0 and abs(o[25] - 0.6) < 1e-4 and abs(o[40] - 0.2) < 1e-4, o
assert not any("filler" in k for p in ("position", "opacity") for k in lay.keyframes(p))


# In an action put away: fillers that never played go, its own keys stay.
def action(l):
    l["position_actions"] = {}
    l["position_keys_actions"] = {"act": [key(10, [0.5, 0.0], filler=True), key(20, [2.0, 0.0]),
                                          key(30, [9.0, 9.0], filler=True)],
                                  "held": [key(10, [0.5, 0.0], filler=True)]}


lay = edit(action)
out = os.path.join(folder, "again.oanim")
assert ops.wm.save_mainfile(filepath=out) == {'FINISHED'}
with zipfile.ZipFile(out) as z:
    text = z.read("document.json").decode()
root = json.loads(text)
saved = next(l for l in root["document"]["layers"] if l["name"] == "lay")["position_keys_actions"]
assert {a: [k["frame"] for k in ks] for a, ks in saved.items()} == {"act": [10, 20]}, saved
assert '"filler' not in text and '"key_together' not in text, "none saved again"

print("old key together files: ok")
