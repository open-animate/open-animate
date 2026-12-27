"""Two Asset Shelves, or two timelines, open at once (in a window, a private copy): a drawing's tile clicked in either shelf
shows it, whatever the other shelf shows, and an action's Rename... in one timeline's list opens its box and renames it.

Run: OpenAnimate --background --python tests/test_two_of_a_kind.py
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile

import _oanim


def in_a_window():
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_two_of_a_kind_")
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

        def go(code, wait=0.1):
            out = oa_remote.run(session, "import json, oanim, _oanim\nwm, ops = oanim.wm, oanim.ops\n"
                                         "doc, L = oanim.data.document, oanim.data.layers\n" + code)
            time.sleep(wait)
            return out.strip()

        def get(expr):
            return json.loads(go("print(json.dumps(%s))" % expr, 0).splitlines()[-1])

        def mouse(x, y, more=""):
            go("wm.mouse_simulate(%f, %f%s)" % (x, y, more), 0.035)

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)

        def laid(areas, layout):
            """The file as it is, saved with these areas, and opened again."""
            path = os.path.join(work, "laid.oanim")
            go("ops.wm.save_copy(filepath=%r)" % path)
            with zipfile.ZipFile(path) as z:
                files = {n: z.read(n) for n in z.namelist()}
            data = json.loads(files["document.json"])
            data["document"]["workspaces"] = {"active": 0, "viewport": 1, "list": [
                {"name": "Layout", "kind": "LAYOUT", "floating": [], "areas": areas, "layout": layout}]}
            files["document.json"] = json.dumps(data).encode()
            with zipfile.ZipFile(path, "w") as z:
                for name, text in files.items():
                    z.writestr(name, text)
            go("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % path, 0.6)
            return path

        def click(x, y, button=0):
            for more in ("", ", %d, True" % button, ", %d, False" % button):
                mouse(x, y, more)
            time.sleep(0.25)

        # --- A drawing of a switch picked by its tile, in either shelf, whatever the other one shows
        go("ops.wm.read_homefile(confirmed='1')\n"
           "for name in 'AB':\n    ops.layer.new(); L.active.name = name\n"
           "    L.active.add_curve([(-.1, -.1), (.1, -.1), (.1, .1)], closed=True, fill=True)\n"
           "for l in L.all(): l.selected = l.name in ('A', 'B')\nops.layer.wrap_in_switch()\nL.active.name = 'Swap'", 0.3)
        shelves = {"split": "X", "ratio": 0.6, "parts": [
            {"split": "Y", "ratio": 0.4, "parts": [
                {"areas": [1], "central": True},
                {"split": "X", "ratio": 0.5, "parts": [{"areas": [2]}, {"areas": [3]}]}]}, {"areas": [4]}]}
        path = laid([{"id": 1, "type": "VIEWPORT"}, {"id": 2, "type": "ASSET_SHELF"}, {"id": 3, "type": "ASSET_SHELF"},
                     {"id": 4, "type": "PROPERTIES"}], shelves)
        SHELF, TILE, SECTIONS = 480, (120, 465), {"Poses": 160, "Actions": 212}
        name = lambda: get("next(l.switch_active for l in L.all() if l.name == 'Swap')")
        for other in (None, "Poses", "Actions"):
            for side in (0, 1):
                go("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nL.active = next(l for l in L.all() if l.name == 'Swap')"
                   % path, 0.5)
                if other:
                    click(SECTIONS[other] + SHELF * (1 - side), 379)
                was = name()
                mouse(TILE[0] + SHELF * side, TILE[1] - 20)
                click(TILE[0] + SHELF * side, TILE[1])
                assert name() != was, ("the tile clicked is shown", other, side, was, name())

        # --- An action renamed from the list of one of two timelines
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new_bone(); L.active.name = 'Rig'\n"
           "ops.armature.bone_add(name='B', head_x='0', head_y='0', tail_x='1', tail_y='0', parent='')\n"
           "ops.anim.action_new(name='Act1')\nops.anim.action_new(name='Act2')", 0.3)
        laid([{"id": 1, "type": "VIEWPORT"}, {"id": 2, "type": "LAYERS"}, {"id": 3, "type": "TIMELINE", "frames": [-3, 60]},
              {"id": 5, "type": "TIMELINE", "frames": [-3, 60]}],
             {"split": "Y", "ratio": 0.4, "parts": [
                 {"split": "X", "ratio": 0.7, "parts": [{"areas": [1], "central": True}, {"areas": [2]}]},
                 {"split": "Y", "ratio": 0.5, "parts": [{"areas": [3]}, {"areas": [5]}]}]})
        go("L.active = next(l for l in L.all() if l.name == 'Rig')", 0.3)
        actions = lambda: get("[x['name'] for x in next(l for l in L.all() if l.name == 'Rig').actions]")
        assert actions() == ["Act1", "Act2"], actions()
        click(1267, 379)
        box = get("_oanim.menu_open()")
        click(box[0] + 60, box[1] + 102, 1)
        box = get("_oanim.menu_open()")
        click(box[0] + 30, box[1] + 14)
        go("wm.key_press_simulate('A', ctrl=True)")
        go("wm.key_press_simulate('F13')")
        go("wm.text_simulate('Walk')", 0.2)
        go("wm.key_press_simulate('Return')", 0.3)
        assert "Walk" in actions() and get("_oanim.menu_open()") is None, (actions(), get("_oanim.menu_open()"))

        # --- A closed group held under a dragged layer opens, with two Layers editors (Open Groups While Dragging)
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new(); L.active.name = 'In1'\n"
           "for l in L.all(): l.selected = l.name == 'In1'\nops.layer.group()\n"
           "next(l for l in L.all() if l.type == 'GROUP').name = 'Grp'\nops.layer.new(); L.active.name = 'One'", 0.3)
        laid([{"id": 1, "type": "VIEWPORT"}, {"id": 2, "type": "LAYERS"}, {"id": 3, "type": "LAYERS"}],
             {"split": "X", "ratio": 0.4, "parts": [{"areas": [1], "central": True}, {"split": "X", "ratio": 0.5, "parts": [
                 {"areas": [2]}, {"areas": [3]}]}]})
        go("next(l for l in L.all() if l.name == 'Grp').expanded = False\n"
           "L.active = next(l for l in L.all() if l.name == 'One')", 0.3)
        go("prefs = json.loads(_oanim.preferences_json())\nprefs['layers_drag_open_groups'] = True\n"
           "_oanim.preferences_load_json(json.dumps(prefs))")
        ids = dict((n, i) for n, i in get("[(l.name, l.id) for l in L.all()]"))
        rows = {r[0]: r[1:] for r in get("_oanim.layers_rows_drawn()")}
        (x, y0), (_, y1) = rows[ids["One"]], rows[ids["Grp"]]
        for side in (0, 1):
            go("next(l for l in L.all() if l.name == 'Grp').expanded = False", 0.2)
            at = x + 60 - 480 * side
            mouse(at, y0 + 11)
            mouse(at, y0 + 11, ", 0, True")
            for k in range(1, 7):
                mouse(at, y0 + 11 + (y1 - y0) * k / 6)
            for _ in range(12):
                mouse(at, y1 + 11)
                time.sleep(0.08)
            opened = get("next(l for l in L.all() if l.name == 'Grp').expanded")
            go("wm.key_press_simulate('Escape')")
            mouse(at, y1 + 11, ", 0, False")
            assert opened, ("held over the closed group, it opens", side)

        # --- A key's Interpolation > Settings... opens over the header of the timeline it was asked in
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new(); L.active.add_primitive('BOX', [(-.2, -.2), (.2, .2)])\n"
           "L.active.keyframe_insert('position', 5)\nL.active.keyframe_insert('position', 20)", 0.3)
        laid([{"id": 1, "type": "VIEWPORT"}, {"id": 3, "type": "TIMELINE", "frames": [-3, 60]},
              {"id": 5, "type": "TIMELINE", "frames": [-3, 60]}],
             {"split": "Y", "ratio": 0.4, "parts": [
                 {"areas": [1], "central": True}, {"split": "Y", "ratio": 0.5, "parts": [{"areas": [3]}, {"areas": [5]}]}]})
        places = []
        for y in (479, 734):
            go("ops.anim.keys_select_all()")
            click(351, y, 1)
            box = get("_oanim.menu_open()")
            assert box, "a right-click on a key opens its menu"
            click(box[0] + 40, box[3] - 16)
            box = get("_oanim.menu_open()")
            assert box, "Settings... opens the settings"
            places.append(box[3])
            go("wm.key_press_simulate('Escape')", 0.2)
            go("wm.key_press_simulate('Escape')", 0.2)
        assert places[0] < 375 and 380 < places[1] < 630, ("each over its own timeline's header", places)

        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("two of a kind: no GL, skipped")
else:
    in_a_window()
print("two of a kind: ok")
