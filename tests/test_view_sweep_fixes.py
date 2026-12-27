"""The view sweep of 2026-12-07: each `# --- ` section builds its own scene and checks one fixed bug.

1. An undo right after a Lock Camera to View wheel zoom, its step still held, undoes only the zoom.
2. Python's float properties refuse nan and inf.
3. Shift Z after a reopen goes back to the mode before Wireframe (saved with the file's shading).
"""
import math
import os
import tempfile
import zipfile
import json

import _oanim
import oanim

ops, wm = oanim.ops, oanim.wm
doc = oanim.data.document
cam = oanim.data.camera
TMP = tempfile.mkdtemp(prefix="oanim_view_sweep_")


def fresh():
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    doc.frame_current = 0
    _oanim.camera_view_reset(800.0, 600.0)


def names():
    return wm.undo_history()[0][: wm.undo_history()[1] + 1]


# --- 1. Undo right after a locked wheel zoom takes back only the zoom
fresh()
assert ops.layer.new() == {"FINISHED"}
oanim.data.layers.active.name = "Keep me"
assert ops.view.camera_lock() == {"FINISHED"} and _oanim.camera_view_request(now=0.0) is None
layers = len(oanim.data.layers.all())
before = names()
assert _oanim.camera_view_wheel_held(0.0, 0.0, 1.0, now=1.0) is True
zoomed = cam.zoom
assert zoomed > 1.01, zoomed
assert names() == before, ("the wheel's step is held till it rests", names())
# Ctrl Z before it rests: the zoom is its own step, and it alone goes.
assert ops.ed.undo() == {"FINISHED"}
assert len(oanim.data.layers.all()) == layers, f"the undo took the layer made before the zoom too: {names()}"
assert abs(cam.zoom - 1.0) < 1e-5, ("the zoom undone", cam.zoom)
assert ops.ed.redo() == {"FINISHED"} and abs(cam.zoom - zoomed) < 1e-5, ("and redone", cam.zoom)
assert ops.ed.undo() == {"FINISHED"} and ops.ed.undo() == {"FINISHED"}
assert len(oanim.data.layers.all()) == layers - 1, "the layer's step is still there to undo"
assert ops.ed.redo() == {"FINISHED"} and len(oanim.data.layers.all()) == layers, "and to redo"
# A redo with a zoom held: the zoom is a change made since, so there is nothing to redo past it.
assert ops.ed.undo() == {"FINISHED"}
assert _oanim.camera_view_wheel_held(0.0, 0.0, 1.0, now=2.0) is True
held = cam.zoom
assert ops.ed.redo() == {"CANCELLED"} and abs(cam.zoom - held) < 1e-5 and names()[-1] == "Move Camera", names()

# --- 2. Float properties refuse nan and inf
fresh()
assert ops.layer.new() == {"FINISHED"}
layer = oanim.data.layers.active
for label, set_it, get_it in (
        ("camera.zoom", lambda v: setattr(cam, "zoom", v), lambda: cam.zoom),
        ("camera.roll", lambda v: setattr(cam, "roll", v), lambda: cam.roll),
        ("camera.position", lambda v: setattr(cam, "position", (v, 0.0)), lambda: cam.position[0]),
        ("layer.location_x", lambda v: setattr(layer, "location_x", v), lambda: layer.location_x),
        ("layer.opacity", lambda v: setattr(layer, "opacity", v), lambda: layer.opacity)):
    was = get_it()
    for bad in (float("nan"), float("inf"), float("-inf")):
        try:
            set_it(bad)
        except ValueError:
            pass
        else:
            raise AssertionError(f"{label} took {bad}: now {get_it()}")
        assert get_it() == was, (label, was, get_it())
cam.zoom = 2.0
assert cam.zoom == 2.0, "a finite number still goes"



# --- 3. Shift Z after a reopen goes back to the mode before Wireframe ----------------------------------------------
fresh()
for before in ("SOLID", "RENDERED"):
    wm.set_shading("mode", before)
    wm.set_shading("mode", "WIREFRAME")
    path = os.path.join(TMP, "shading_%s.oanim" % before.lower())
    assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
    fresh()
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {"FINISHED"}
    assert wm.shading()["mode"] == "WIREFRAME"
    assert ops.view.wireframe_toggle() == {"FINISHED"}
    assert wm.shading()["mode"] == before, ("Shift Z after a reopen", before, wm.shading()["mode"])
# A file from before it was saved: the other of Solid and Rendered, as it was.
old = os.path.join(TMP, "shading_old.oanim")
with zipfile.ZipFile(os.path.join(TMP, "shading_solid.oanim")) as src, zipfile.ZipFile(old, "w") as dst:
    for item in src.infolist():
        data = src.read(item.filename)
        if item.filename.endswith(".json") and b'"mode_last"' in data:
            j = json.loads(data)
            shading = [j]
            while "mode_last" not in shading[0].get("viewport_shading", {}):
                shading = [v for d in shading for v in d.values() if isinstance(v, dict)] + shading[1:]
            assert shading[0]["viewport_shading"].pop("mode_last") == "SOLID", "saved with the file"
            data = json.dumps(j).encode("utf-8")
        dst.writestr(item, data)
fresh()
assert ops.wm.open_mainfile(filepath=old, confirmed="1") == {"FINISHED"}
assert ops.view.wireframe_toggle() == {"FINISHED"} and wm.shading()["mode"] == "RENDERED", wm.shading()["mode"]

print("test_view_sweep_fixes passed")
