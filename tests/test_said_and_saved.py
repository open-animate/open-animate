"""A file is never left cut short by a disk with no room (a project's older versions, a brush's own file), what a PDF of
several frames goes without is said whatever frame is shown, and smaller edits do what they say: a second grid's panel, a dot too close to speed up, a pose pasted where it was on screen,
the ghosts of a layer that moves with another.

Run with:  OpenAnimate --background --python tests/test_said_and_saved.py
"""

import json
import math
import os
import sys
import tempfile
import zipfile

import oanim
from oanim import _oanim

ops, wm = oanim.ops, oanim.wm
FIN, NO = {"FINISHED"}, {"CANCELLED"}
DIR = tempfile.mkdtemp()


def fresh():
    global doc, layers
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc, layers = oanim.data.document, oanim.data.layers
    doc.auto_key, doc.auto_freeze_keys, doc.frame_current = True, False, 0


def go(frame):
    doc.frame_current = frame


def box(x, y, w=1.0):
    return [(x, y), (x + w, y), (x + w, y + w), (x, y + w)]


def drawing(name, x=0, y=0):
    assert ops.layer.new() == FIN
    layers.active.name = name
    layers.active.add_curve(box(x, y), closed=True, fill=True)
    return layers[name]


class NoRoom:
    """Files can't grow past `size` bytes, as on a full disk."""

    def __init__(self, size):
        self.size = size

    def __enter__(self):
        import resource
        import signal
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (self.size, resource.getrlimit(resource.RLIMIT_FSIZE)[1]))

    def __exit__(self, *_):
        import resource
        resource.setrlimit(resource.RLIMIT_FSIZE, (resource.getrlimit(resource.RLIMIT_FSIZE)[1],) * 2)


# --- Save Versions: a save that fails leaves the older versions as they were --------------------------------------------------
if sys.platform != "win32":
    fresh()
    folder = os.path.join(DIR, "versions")
    os.makedirs(folder)
    path = os.path.join(folder, "walk.oanim")
    prefs = json.loads(_oanim.preferences_json())
    prefs["save_versions"] = 3
    assert _oanim.preferences_load_json(json.dumps(prefs))

    def versions():
        out = {}
        for name in sorted(os.listdir(folder)):
            with zipfile.ZipFile(os.path.join(folder, name)) as z:
                out[name] = json.loads(z.read("document.json"))["document"]["layers"][0]["name"]
        return out

    for i in range(1, 6):
        layers.all()[0].name = "Take %d" % i
        assert ops.wm.save_as_mainfile(filepath=path) == FIN
    was = versions()
    assert was == {"walk.oanim": "Take 5", "walk.oanim1": "Take 4", "walk.oanim2": "Take 3", "walk.oanim3": "Take 2"}, was
    layer = layers.all()[0]
    layer.name = "Take 6"
    for i in range(300):
        layer.add_curve([(math.sin(i * 7 + k * 3), math.cos(i * 5 + k * k)) for k in range(12)], closed=True)
    with NoRoom(max(os.path.getsize(os.path.join(folder, n)) for n in os.listdir(folder)) + 2000):
        for _ in range(3):
            assert ops.wm.save_mainfile() == NO
    assert versions() == was, versions()
    assert ops.wm.save_mainfile() == FIN
    assert list(versions().values()) == ["Take 6", "Take 5", "Take 4", "Take 3"], versions()

# --- A small file (an order of brushes, a pen, the preferences) is replaced whole or not at all -------------------------------
if sys.platform != "win32":
    path = os.path.join(DIR, "small.json")
    assert _oanim.file_replace(path, "first") and open(path).read() == "first"
    with NoRoom(1000):
        assert not _oanim.file_replace(path, "x" * 5000)
    assert open(path).read() == "first" and os.listdir(DIR).count("small.json@") == 0
    assert _oanim.file_replace(path, "x" * 5000) and os.path.getsize(path) == 5000

# --- Export PDF of a range: what any of its pages goes without is said, whatever frame is shown ------------------------------
fresh()
drawing("Art")
ops.layer.select_none()
assert ops.layer.new_raster() == FIN
raster = layers.active
_oanim.layer_raster_fill(raster.id, -100, -100, 100, 100, 1.0, 0.0, 0.0, 1.0)
raster.keyframe_insert("visible", 0)
raster.visible = False
go(10)
raster.visible = True
for frame in (0, 10):
    go(frame)
    assert ops.export.pdf(filepath=os.path.join(DIR, "a.pdf"), frames="RANGE", frame_start=0, frame_end=12) == FIN
    assert "Left out: 1 raster layer" in _oanim.banner_report()[3], (frame, _oanim.banner_report())
go(0)
assert ops.export.pdf(filepath=os.path.join(DIR, "a.pdf"), frames="RANGE", frame_start=0, frame_end=5) == FIN
assert "Left out" not in _oanim.banner_report()[3]

# --- A second grid: its panel says the size it was made with, and changing its place keeps it ---------------------------------
fresh()
assert ops.layer.new() == FIN
assert ops.mesh.primitive_grid_add(columns="6", rows="2") == FIN
first = layers.active.point_count
assert ops.mesh.primitive_grid_add(x="3") == FIN
second = layers.active.point_count - first
assert wm.redo_last(x="3.1") is not False
assert layers.active.point_count - first == second

# --- Dot Speed where there is no room for it: refused, the key as it was -------------------------------------------------------
for interp in ("SMOOTH", "EASE_IN"):
    fresh()
    hand = drawing("Hand")
    hand.selected = True
    for frame, x in ((10, 0.1), (12, 1.0), (30, 0.5)):
        go(frame)
        hand.location_x = x
    hand.keyframe_set("position", 12, interp=interp)
    go(11)
    was = [(k["frame"], k["interp"]) for k in hand.keyframes("position")]
    assert ops.anim.motion_path_dot_speed(layer=str(hand.id), frame="11", speed="0.5") == NO
    assert [(k["frame"], k["interp"]) for k in hand.keyframes("position")] == was

# --- Paste Pose, Same Place: where it was on screen, though its layer has moved or turned since ------------------------------
for turned in (False, True):
    fresh()
    art = drawing("Art")
    for frame, side in ((5, 1), (15, -1)):
        go(frame)
        for i in range(4):
            art.set_point(i, (0.1 + i * 0.1 * side, 0.2 + (i % 2) * 0.3))
        art.location_x = 0.3 * side
        if turned:
            art.rotation = 25 * side
    layers.active = art
    art.selected = True
    go(5)
    was = [p[:2] for p in art.shown()[0]]
    art.select_points([0, 1, 2, 3])
    assert ops.pose.copy() == FIN
    go(15)
    assert ops.pose.paste(paste_as="PLACE") == FIN
    off = max(math.dist(p[:2], q) for p, q in zip(art.shown()[0], was))
    assert off < 1e-3, (turned, off)

# --- Onion skins on keyframes: a reference and a driven layer have ghosts where what moves them is keyed ---------------------
fresh()
moved = drawing("Moved")
for frame, x in ((10, 0.4), (20, 0.8)):
    go(frame)
    moved.rotation = x * 30
go(0)
for layer in layers.all():
    layer.selected = layer.id == moved.id
layers.active = moved
assert ops.layer.make_reference() == FIN
layers.active.name = "Copy"
driven = drawing("Driven", 2)
var = {"name": "var", "layer": moved.id, "path": "rotation", "component": -1}
assert ops.anim.driver_add(layer=str(driven.id), path="rotation", vars=json.dumps([var]), expression="var") == FIN
doc.onion_skin, doc.onion_before, doc.onion_after = True, 2, 2
go(15)
for name in ("Moved", "Copy", "Driven"):
    for layer in layers.all():
        layer.selected = layer.name == name
    layers.active = layers[name]
    assert sorted(g["frame"] for g in wm.onion_frames()) == [10, 20], name

print("said and saved ok")
