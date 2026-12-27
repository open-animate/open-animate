"""Edit Brush: a saved brush's own settings and name changed, in the project (one step to undo) and in the asset library
(an app brush getting a version of its own, the app's staying), its place in its group and whose it is kept; the header's
changes waiting for Save. In a window: opened from a brush's right-click with no tabs, Save and Cancel, the brush drawn
with before put back, and closing it with changes asking first.

Run with:  OpenAnimate --background --python tests/test_brush_edit.py
"""

import json
import pathlib
import shutil
import tempfile

import oanim
import _oanim

ops, wm = oanim.ops, oanim.wm
root = pathlib.Path(tempfile.mkdtemp(prefix="oanim_brush_edit_"))
library = root / "Library"
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}
ops.wm.read_homefile(confirmed="1")
ops.layer.new()


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, setting


def project():
    return {p["name"]: p["brush"] for p in oanim.assets.brush_presets()}


def in_library():
    return {p["name"]: p["brush"] for p in oanim.assets.brush_presets(True)}


def names(group):
    return [p["name"] for p in oanim.assets.brush_presets(True) if p["group"] == group]


def close(a, b):
    return abs(a - b) < 1e-5


# --- The project's: its settings and name, one step to undo, the lines drawn with it still naming it
ops.brush.preset_load(preset="Ink", library="1", target="TOOL")
for name in ("One", "Two"):
    assert ops.brush.preset_add(name=name, target="TOOL") == {"FINISHED"}
layer = oanim.data.layers.active
layer.add_curve([(-0.5, 0.0), (0.5, 0.0)])
ops.mesh.select_all()
assert ops.brush.preset_load(preset="One", library="0") == {"FINISHED"}
look = layer.shape_brush(0)["spacing"]
ops.brush.preset_load(preset="One", library="0", target="TOOL")
tool("spacing", 0.33)
assert ops.brush.preset_edit(preset="One", name="Two") == {"CANCELLED"}, "taken"
assert ops.brush.preset_edit(preset="Nope") == {"CANCELLED"}
assert ops.brush.preset_edit(preset="One", name=" Mine ") == {"FINISHED"}
assert [p["name"] for p in oanim.assets.brush_presets()] == ["Mine", "Two"], "in its place"
assert close(project()["Mine"]["spacing"], 0.33) and _oanim.brush_shown_name() == "Mine"
assert layer.shape_brush(0)["preset"] == "Mine" and layer.shape_brush(0)["spacing"] == look, "drawn lines keep their look"
ops.ed.undo()
assert sorted(project()) == ["One", "Two"] and not close(project()["One"]["spacing"], 0.33)

# --- An app brush: the library gets a version of it, and with a new name one beside it
pens = names("Pens")
ops.brush.preset_load(preset="Marker", library="1", target="TOOL")
own = in_library()["Marker"]["spacing"]
tool("spacing", 0.41)
assert ops.brush.preset_edit(preset="Marker", library="1") == {"FINISHED"}
assert close(in_library()["Marker"]["spacing"], 0.41) and names("Pens") == pens, "in its place"
assert _oanim.brush_shown_name() == "Marker", "drawn with as saved"
tool("spacing", 0.42)
assert ops.brush.preset_edit(preset="Marker", library="1", name="Pencil") == {"CANCELLED"}, "taken"
assert close(in_library()["Marker"]["spacing"], 0.41)
assert ops.brush.preset_edit(preset="Marker", library="1", name="Fat Marker") == {"FINISHED"}
now = names("Pens")
assert now[pens.index("Marker")] == "Fat Marker" and set(now) == set(pens) | {"Fat Marker"}, now
assert close(in_library()["Fat Marker"]["spacing"], 0.42)
assert in_library()["Marker"]["spacing"] == own, "the app's shows again"
# Its case alone, one file on some disks.
assert ops.brush.preset_edit(preset="Fat Marker", library="1", name="fat marker") == {"FINISHED"}
assert "fat marker" in in_library() and "Fat Marker" not in in_library()
assert [f.name for f in library.rglob("*.oabrush")] == ["fat marker.oabrush"], list(library.rglob("*.oabrush"))

# --- A brush both pens draw with, renamed or deleted from one: the other goes on naming it, and can still be picked
for on, off in (("FILL_PEN", "FREEHAND"), ("FREEHAND", "FILL_PEN")):
    ops.wm.read_homefile(confirmed="1")
    ops.wm.tool_draw(mode="FREEHAND")
    ops.brush.preset_load(preset="Ink", library="1", target="TOOL")
    assert ops.brush.preset_add(name="Shared", library="1", target="TOOL") == {"FINISHED"}
    for mode in (off, on):
        ops.wm.tool_draw(mode=mode)
        assert ops.brush.preset_load(preset="Shared", library="1", target="TOOL") == {"FINISHED"}
    assert ops.brush.preset_edit(preset="Shared", library="1", name="Renamed") == {"FINISHED"}
    ops.wm.tool_draw(mode=off)
    assert wm.draw_settings()["mode"] == off, "the pen's button works"
    assert _oanim.brush_shown_name() == "Renamed", (off, _oanim.brush_shown_name())
    ops.brush.preset_remove(preset="Renamed", library="1")
    assert "Renamed" not in in_library()
    for mode in (on, off):
        ops.wm.tool_draw(mode=mode)
        assert wm.draw_settings()["mode"] == mode, ("its brush gone", mode)
# One in the file, each pen left and come back to since.
ops.wm.tool_draw(mode="FREEHAND")
ops.brush.preset_load(preset="Ink", library="1", target="TOOL")
assert ops.brush.preset_add(name="Filed", target="TOOL") == {"FINISHED"}
for mode in ("FILL_PEN", "FREEHAND", "FILL_PEN", "FREEHAND"):
    ops.wm.tool_draw(mode=mode)
    ops.brush.preset_load(preset="Filed", library="0", target="TOOL")
ops.wm.tool_draw(mode="FILL_PEN")
assert ops.brush.preset_edit(preset="Filed", library="0", name="Filed Two") == {"FINISHED"}
# (The name kept with the pen's brush: the one shown goes by its settings.)
assert json.loads(_oanim.ipad_brush_key())["preset"] == "Filed Two", ("the pen in use", _oanim.ipad_brush_key())
for mode in ("FILL_PEN", "FREEHAND", "FILL_PEN"):
    ops.wm.tool_draw(mode=mode)
    assert json.loads(_oanim.ipad_brush_key())["preset"] == "Filed Two", (mode, _oanim.ipad_brush_key())
# (Come back to with the brush it had, and left again: it is the file's still, so a rename in the file reaches it.)
ops.brush.preset_load(preset="Filed Two", library="0", target="TOOL")
for mode in ("FREEHAND", "FILL_PEN", "FREEHAND"):
    ops.wm.tool_draw(mode=mode)
ops.brush.preset_load(preset="Filed Two", library="0", target="TOOL")
assert ops.brush.preset_edit(preset="Filed Two", library="0", name="Filed Three") == {"FINISHED"}
ops.wm.tool_draw(mode="FILL_PEN")
assert json.loads(_oanim.ipad_brush_key())["preset"] == "Filed Three", _oanim.ipad_brush_key()
shutil.rmtree(root, ignore_errors=True)


def in_a_window():
    import json
    import os
    import shutil
    import subprocess
    import sys
    import tempfile
    import time
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_brush_edit_")
    session = os.path.join(work, "private.json")
    start = os.path.join(work, "start.py")
    with open(start, "w") as f:
        f.write("import json, os, _oanim\nport = _oanim.remote_start(0)\n"
                "json.dump({'pid': os.getpid(), 'port': port, 'token': _oanim.remote_token()}, open(%r, 'w'))\n"
                % session)
    env = oa_remote.private_env(LOCALAPPDATA=os.path.join(work, "appdata"))
    os.makedirs(env["LOCALAPPDATA"])
    proc = subprocess.Popen([sys.executable, "--python", start], env=env, cwd=work, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    try:
        for _ in range(120):
            if os.path.exists(session) and os.path.getsize(session) > 0:
                break
            assert proc.poll() is None, "the private copy closed"
            time.sleep(0.5)
        time.sleep(0.5)
        oa_remote.move_to_left_monitor(json.load(open(session))["pid"])

        def go(code, wait=0.06):
            out = oa_remote.run(session, "import json, oanim, _oanim\nwm, ops = oanim.wm, oanim.ops\n" + code)
            time.sleep(wait)
            return out.strip()

        def places():
            return json.loads(go("print(json.dumps(_oanim.brush_window_places()))"))

        def mouse(x, y, more=""):
            go("wm.mouse_simulate(%f, %f%s)" % (x, y, more))

        def click(name, button=0):
            x0, y0, x1, y1 = places()[name]
            for more in ("", ", %d, True" % button, ", %d, False" % button):
                mouse((x0 + x1) / 2, (y0 + y1) / 2, more)
            time.sleep(0.25)

        def edit(brush):
            click("brush:" + brush, 1)
            click("menu:Edit")

        def state():
            return tuple(json.loads(go("print(json.dumps(_oanim.brush_edit_state()))")))

        def tool():
            return json.loads(go("print(_oanim.ipad_brush_key())"))

        def saved(name):
            return json.loads(go("print(json.dumps({p['name']: p['brush'] for p in oanim.assets.brush_presets(True)}.get(%r)))"
                                 % name))

        def set_tool(setting, value):
            go("ops.brush.setting_set(setting=%r, value=%r, target='TOOL')" % (setting, str(value)), 0.15)

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_draw(mode='FREEHAND')\n"
           "ops.brush.preset_load(preset='Ink', library='1', target='TOOL')", 0.3)
        set_tool("spacing", 0.27)
        go("_oanim.brush_settings_open(True, True)", 0.8)
        small = places()["window"]

        # --- Opened on it alone: no tabs, nothing to save yet, the Draw tool drawing with it
        edit("Marker")
        now = places()
        assert state() == ("Marker", False) and {"save", "cancel", "name"} <= set(now), now
        assert "tab:Brushes" not in now and "add" not in now
        assert tool()["preset"] == "Marker"
        click("save")
        assert state() == ("Marker", False), "nothing changed: Save is off"

        # --- Cancel: the brush as it was, and the one before with what was changed on it
        was = saved("Marker")
        set_tool("spacing", 0.5)
        assert state() == ("Marker", True)
        go("wm.set_draw(line_width=0.09)\nops.brush.preset_update(size='1')", 0.2)
        assert saved("Marker") == was, "the header's size waits for Save"
        click("cancel")
        assert state() == ("", False) and saved("Marker") == was
        assert tool()["preset"] == "Ink" and abs(tool()["spacing"] - 0.27) < 1e-5, tool()
        assert "tab:Brushes" in places() and places()["window"] == small, "the Brushes page again"

        # --- Save, from another brush drawn with meanwhile
        edit("Marker")
        set_tool("spacing", 0.5)
        time.sleep(0.2)
        go("ops.brush.preset_load(preset='Pencil', library='1', target='TOOL')", 0.3)
        assert state() == ("Marker", True), "the edit goes on"
        click("save")
        assert abs(saved("Marker")["spacing"] - 0.5) < 1e-5 and state() == ("", False)
        assert tool()["preset"] == "Pencil", "what is drawn with stays"

        # --- Cancel with the other pen picked meanwhile: the pen left has its brush back as it was
        go("ops.wm.tool_draw(mode='FILL_PEN')\nops.brush.preset_load(preset='Mouse', library='1', target='TOOL')", 0.3)
        own = tool()["roundness"]
        edit("Mouse")
        set_tool("roundness", 0.3)
        time.sleep(0.2)
        go("ops.wm.tool_draw(mode='FREEHAND')", 0.3)
        assert state() == ("Mouse", True) and tool()["preset"] == "Pencil"
        click("cancel")
        assert state() == ("", False) and tool()["preset"] == "Pencil"
        go("ops.wm.tool_draw(mode='FILL_PEN')", 0.2)
        assert tool()["preset"] == "Mouse" and abs(tool()["roundness"] - own) < 1e-5, tool()["roundness"]
        go("ops.wm.tool_draw(mode='FREEHAND')", 0.2)

        # --- A new name, and one that's taken
        edit("Marker")
        go("wm.mouse_simulate(0, 0)")
        x0, y0, x1, y1 = places()["name"]
        for more in ("", ", 0, True", ", 0, False"):
            mouse(x1 - 8, (y0 + y1) / 2, more)
        go("wm.text_simulate(' Two')", 0.2)
        assert state() == ("Marker", True)
        click("save")
        assert saved("Marker Two") is not None, "renamed"
        assert "brush:Marker Two" in places() and tool()["preset"] == "Marker Two"

        # --- Closed with changes on it: it asks
        edit("Tapered")
        set_tool("spacing", 0.6)
        go("_oanim.brush_settings_open(True, True)", 0.4)
        assert "ask:Save" in places() and state() == ("Tapered", True)
        click("ask:Cancel")
        assert "ask:Save" not in places() and state() == ("Tapered", True), "stays"
        go("_oanim.brush_edit_open('Mouse', True)", 0.4)
        click("ask:Don't Save")
        assert state() == ("Mouse", False), "on to the next"
        assert abs(saved("Tapered")["spacing"] - 0.6) > 1e-3
        go("_oanim.brush_settings_open(True, True)", 0.4)
        assert state() == ("", False) and "tab:Brushes" in places(), "nothing changed: nothing asked"

        # --- A brush that goes ends its edit
        go("ops.brush.preset_add(name='Mine', target='TOOL')\n_oanim.brush_edit_open('Mine', False)", 0.4)
        assert state()[0] == "Mine"
        go("ops.brush.preset_remove(preset='Mine', library='0')", 0.4)
        assert state() == ("", False)

        # --- Another project opened, with a brush of that name too: the edit was the first one's, and ends
        projects = [os.path.join(work, "project %d.oanim" % n) for n in (1, 2)]
        for path, spacing in zip(projects, (0.1, 0.3)):
            go("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_draw(mode='FREEHAND')\n"
               "ops.brush.setting_set(setting='spacing', value='%s', target='TOOL')\n"
               "ops.brush.preset_add(name='Mine', target='TOOL')\nops.wm.save_as_mainfile(filepath=%r)" % (spacing, path), 0.4)
        go("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % projects[0], 0.4)
        go("_oanim.brush_edit_open('Mine', False)", 0.4)
        go("ops.brush.setting_set(setting='spacing', value='0.8', target='TOOL')", 0.4)
        assert state() == ("Mine", True)
        go("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % projects[1], 0.6)
        assert state() == ("", False), "another project's brush"
        go("_oanim.brush_settings_open(True, True)", 0.4)

        # --- Brush Settings itself: no row under the pad
        click("tab:Brush Settings")
        assert not {"save", "cancel", "add"} & set(places())
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("brush edit: no GL, the window skipped")
else:
    in_a_window()
print("brush edit: ok")
