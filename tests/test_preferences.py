"""Preferences: the settings the Preferences window sets do what they say, and the preferences go through their JSON
and back whole.

Run with:  OpenAnimate --background --python tests/test_preferences.py
"""

import json
import pathlib
import tempfile

import _oanim
import oanim

doc = oanim.data.document
tmp = pathlib.Path(tempfile.mkdtemp())


def prefs():
    return json.loads(_oanim.preferences_json())


def load(**changes):
    p = prefs()
    p.update(changes)
    assert _oanim.preferences_load_json(json.dumps(p))


start = prefs()

# --- A keymap file with fields of the wrong kind: each as if left out, the rest taken
damaged = [{"keymap": "Window", "items": [{"idname": "ed.undo", "type": "Z", "ctrl": 1, "shift": "yes", "alt": None, "active": []},
                                          {"idname": 5, "type": ["Z"]}, {"idname": "ed.redo", "type": "Z", "ctrl": True}]}]
assert _oanim.keymap_load_changes(json.dumps(damaged))
items = {i[1]: i for i in _oanim.keymap_items() if i[1] in ("ed.undo", "ed.redo")}
assert "Ctrl Z" in items["ed.redo"] and "Z" in items["ed.undo"], items
load(keymap=damaged if isinstance(start["keymap"], list) else json.dumps(damaged))
_oanim.keymap_load_changes("[]")
load(keymap=start["keymap"])

# --- New documents take Frame Rate, End Frame and Auto-Key from the preferences.
load(new_fps=12, new_frame_end=48, new_auto_key=False)
assert oanim.ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
doc = oanim.data.document
assert abs(doc.fps - 12) < 1e-6, doc.fps
assert doc.frame_end == 48, doc.frame_end
assert not doc.auto_key
load(new_fps=24, new_frame_end=250, new_auto_key=True)
assert oanim.ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
doc = oanim.data.document
assert abs(doc.fps - 24) < 1e-6 and doc.frame_end == 250 and doc.auto_key

# --- New Vector Layers' Key Whole Drawing: off, a new vector layer starts with it off; on again, on.
load(new_key_whole_drawing=False)
oanim.ops.layer.new()
assert not oanim.data.layers.active.key_whole_drawing, "Key Whole Drawing off in Preferences"
load(new_key_whole_drawing=True)
oanim.ops.layer.new()
assert oanim.data.layers.active.key_whole_drawing

# --- New Keys: the interpolation a new key gets.
load(new_keys=dict(prefs()["new_keys"], interp="LINEAR"))
assert prefs()["new_keys"]["interp"] == "LINEAR"
load(new_keys=dict(prefs()["new_keys"], interp="SMOOTH"))

# --- Undo Steps: how many steps the history keeps.
load(undo_steps=5)
assert _oanim.undo_steps_max() == 5
for i in range(12):
    oanim.ops.layer.new()
names, active = oanim.wm.undo_history()
assert len(names) <= 5, (len(names), names)
load(undo_steps=64)
assert _oanim.undo_steps_max() == 64
load(undo_steps=100000)
assert prefs()["undo_steps"] == 256, "kept in its range"
load(undo_steps=64)

# --- Save Versions: each save keeps the file it writes over beside it, the newest as .oanim1.
path = tmp / "walk.oanim"
load(save_versions=2)
for i in range(4):
    oanim.ops.layer.new()
    assert oanim.ops.wm.save_as_mainfile(filepath=str(path)) == {'FINISHED'}
assert (tmp / "walk.oanim1").exists() and (tmp / "walk.oanim2").exists()
assert not (tmp / "walk.oanim3").exists(), "only two kept"
assert (tmp / "walk.oanim1").stat().st_size <= path.stat().st_size
load(save_versions=0)
oanim.ops.layer.new()
before = (tmp / "walk.oanim1").read_bytes()
assert oanim.ops.wm.save_mainfile() == {'FINISHED'}
assert (tmp / "walk.oanim1").read_bytes() == before, "0 keeps none"

# --- The keymap's changes: a shortcut turned off is kept off, and goes back with the rest.
items = [i for i in oanim.keymap.items() if i[0] == "Window"]
assert items
changes = json.loads(oanim.keymap.changes())
assert changes == [], changes
window = [{"idname": "wm.save_mainfile", "type": "S", "ctrl": True, "shift": False, "alt": False, "active": False}]
window.append({"idname": "view.frame_all", "type": "F12", "ctrl": True, "shift": False, "alt": False, "active": True})
oanim.keymap.load_changes(json.dumps([{"keymap": "Window", "items": window}]))
changed = json.loads(oanim.keymap.changes())
assert [c["keymap"] for c in changed] == ["Window"], changed
window_now = [i for i in oanim.keymap.items() if i[0] == "Window"]
assert ("Window", "view.frame_all", "Ctrl F12") in window_now, window_now
assert len(window_now) == 2, window_now
assert prefs()["keymap"] == changed, "kept in the preferences"
# Through the preferences' JSON and back.
saved = _oanim.preferences_json()
_oanim.preferences_factory()
assert json.loads(oanim.keymap.changes()) == [], "factory puts the keymap back"
assert _oanim.preferences_load_json(saved)
assert json.loads(oanim.keymap.changes()) == changed
oanim.keymap.load_changes("[]")
assert json.loads(oanim.keymap.changes()) == []

# --- A shortcut a script adds after the start (Import Previous Settings runs the older version's) is the app's own from
# then on, as a startup script's is: there whatever is changed, put back or loaded, and no change of the person's.
window_now = [i for i in oanim.keymap.items() if i[0] == "Window"]
oanim.keymap.load_changes(json.dumps([{"keymap": "Window", "items": [
    {"idname": i[1], "type": i[2].split()[-1], "ctrl": "Ctrl" in i[2], "shift": "Shift" in i[2], "alt": "Alt" in i[2],
     "active": True} for i in window_now] + [{"idname": "view.frame_all", "type": "F12", "ctrl": True}]}]))
with_own = [i for i in oanim.keymap.items() if i[0] == "Window"]
assert len(with_own) == len(window_now) + 1
oanim.keymap.add("Window", "screen.animation_play", "F9", alt=True)
oanim.keymap.add("Viewport", "screen.animation_play", "F9", alt=True)
added = ("Window", "screen.animation_play", "Alt F9")
assert [i for i in oanim.keymap.items() if i[0] == "Window"] == window_now + [added] + with_own[-1:], "before the person's own"
assert [c["keymap"] for c in json.loads(oanim.keymap.changes())] == ["Window"]
assert _oanim.preferences_load_json(json.dumps(dict(prefs(), keymap=[])))
assert [i for i in oanim.keymap.items() if i[0] == "Window"] == window_now + [added], "gone with the preferences read again"
assert ("Viewport", "screen.animation_play", "Alt F9") in oanim.keymap.items()
assert json.loads(oanim.keymap.changes()) == []
_oanim.preferences_factory()
assert added in oanim.keymap.items()
# Added again, it is there once.
oanim.keymap.add("Window", "screen.animation_play", "F9", alt=True)
assert oanim.keymap.items().count(added) == 1

# --- Themes and the rest go through the JSON and back whole.
load(theme=dict(prefs()["theme"], text="#123456"), theme_preset="Light", ui_scale=1.25, zoom_speed=2.0,
     zoom_to_mouse=False, invert_zoom_wheel=True, developer_extras=True, python_tooltips=True,
     log_operators=True, show_frame_time=True, auto_save=False, auto_save_minutes=7, recent_files=3)
once = prefs()
assert once["theme"]["text"].lower() == "#123456", once["theme"]
assert once["theme_preset"] == "Light" and once["ui_scale"] == 1.25 and once["zoom_speed"] == 2.0
assert not once["zoom_to_mouse"] and once["invert_zoom_wheel"] and once["log_operators"]
assert once["auto_save_minutes"] == 7 and once["recent_files"] == 3
assert _oanim.preferences_load_json(json.dumps(once))
assert prefs() == once, "the same back"
# Out of range and not numbers: kept in range, or left as they were.
load(ui_scale=9.0, zoom_speed=-1.0, auto_save_minutes=0, recent_files=1000, new_frame_end=0)
p = prefs()
assert p["ui_scale"] == 2.0 and p["zoom_speed"] == 0.25 and p["auto_save_minutes"] == 1, p
assert p["recent_files"] == 30 and p["new_frame_end"] == 1, p
assert not _oanim.preferences_load_json("not json")

# --- Load Factory Preferences: everything as the app comes, the asset library kept.
_oanim.preferences_factory()
f = prefs()
assert f["ui_scale"] == 1.0 and f["theme_preset"] == "Default" and f["undo_steps"] == 64
assert not f["developer_extras"] and f["zoom_to_mouse"]
assert f["asset_library"] == start["asset_library"]

# The viewport's quality is this computer's (Preferences > System > Viewport), the render's the document's: an older
# file's viewport_quality and viewport_samples open without touching them.
prefs = json.loads(_oanim.preferences_json())
assert (prefs["viewport_quality"], prefs["viewport_samples"]) == (12, 4), prefs
prefs["viewport_quality"], prefs["viewport_samples"] = 99, 0
assert _oanim.preferences_load_json(json.dumps(prefs))
now = json.loads(_oanim.preferences_json())
assert (now["viewport_quality"], now["viewport_samples"]) == (64, 1), "held to 1-64 and 1-16"
prefs["viewport_quality"], prefs["viewport_samples"] = 7, 2
assert _oanim.preferences_load_json(json.dumps(prefs))
with tempfile.TemporaryDirectory() as folder:
    path = str(pathlib.Path(folder) / "older.oanim")
    assert oanim.ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
    import zipfile
    with zipfile.ZipFile(path) as z:
        names = z.namelist()
        body = {n: z.read(n) for n in names}
    main = next(n for n in names if n.endswith(".json") and b'"render_quality"' in body[n])
    assert b'"viewport_quality"' not in body[main], "no longer saved with the document"
    doc_json = json.loads(body[main])
    doc_json["viewport_quality"], doc_json["viewport_samples"] = 3, 16
    body[main] = json.dumps(doc_json).encode()
    with zipfile.ZipFile(path, "w") as z:
        for n in names:
            z.writestr(n, body[n])
    assert oanim.ops.wm.open_mainfile(filepath=path) == {'FINISHED'}
    now = json.loads(_oanim.preferences_json())
    assert (now["viewport_quality"], now["viewport_samples"]) == (7, 2), "an older file's leave the preferences be"

print("test_preferences: OK")
