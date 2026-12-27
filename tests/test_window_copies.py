"""What a window's menus and drags change is what they name (a private copy): a library brush replaced and duplicated from its
row's menu; a switch's tile deleted without the other layers picked; a split area and a duplicated workspace copies of what they
were made from; a midpoint and a mask card dragged put back by Esc or a right click; Scale With Brush Size pressed twice; and
Esc in the script editor keeping what was typed.
Run: OpenAnimate --background --python tests/test_window_copies.py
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
    work = tempfile.mkdtemp(prefix="oanim_copies_")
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
            go("wm.mouse_simulate(%f, %f%s)" % (x, y, more), 0.06)

        def click(x, y, button=0):
            for more in ("", ", %d, True" % button, ", %d, False" % button):
                mouse(x, y, more)
            time.sleep(0.15)

        def key(name, **held):
            go("wm.key_press_simulate(%r%s)" % (name, "".join(", %s=True" % k for k in held)), 0.25)

        def type_in(text):
            go("wm.text_simulate(%r)" % text, 0.25)

        def steps():
            names, at = get("list(wm.undo_history())")
            return names[:at + 1]

        def bones():
            return get("[{k: v for k, v in b.items() if not k.startswith('select')} for b in L.active.bones]")

        def unsaved():
            return get("list(_oanim.file_state())")[1]

        def drag(a, by, end):
            """Dragged from `a`, and let go of, or first put back with Esc or a right click."""
            mouse(*a)
            mouse(*a)
            mouse(*a, ", 0, True")
            for t in (.3, .6, 1):
                mouse(a[0] + by[0] * t, a[1] + by[1] * t, ", None, True")
            b = (a[0] + by[0], a[1] + by[1])
            if end == "Escape":
                key("Escape")
            elif end == "right":
                mouse(*b, ", 1, True")
                mouse(*b, ", 1, False")
            mouse(*b, ", 0, False")
            time.sleep(0.2)

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)

        def saved():
            path = os.path.join(work, "now.oanim")
            go("ops.wm.save_copy(filepath=%r)" % path)
            with zipfile.ZipFile(path) as z:
                return json.loads(z.read("document.json"))

        def find(tree, name):
            """Every value kept under `name`, anywhere in a saved file."""
            if isinstance(tree, dict):
                return [v for k, v in tree.items() if k == name] + [x for v in tree.values() for x in find(v, name)]
            return [x for v in tree for x in find(v, name)] if isinstance(tree, list) else []

        def menu(x, y, down):
            """The menu a right click opens there, its item `down` pixels from the top picked (from the end: negative)."""
            click(x, y, 1)
            time.sleep(0.2)
            box = get("_oanim.menu_open()")
            assert box, "no menu"
            click(box[0] + 40, box[1] + down if down > 0 else box[3] + down)
            time.sleep(0.4)

        # --- Scale With Brush Size pressed twice leaves the grain as it was
        go("ops.wm.read_homefile(confirmed='1')\nL.active.add_curve([(-.5, 0), (0, .2), (.5, 0)], closed=False)\n"
           "ops.mesh.select_all()\nwm.brush_settings_open('SHAPES', 'SETTINGS')\n_oanim.brush_settings_advanced_set(True)", 0.6)
        click(487, 574)
        click(520, 574)
        click(749, 280)
        drag((995, 334), (60, 0), "")

        def grain():
            tree = saved()
            return find(tree, "grainScale"), find(tree, "grainFollowSize")
        first = grain()
        click(867, 358)
        followed = grain()
        click(867, 358)
        assert followed[1] == [True] and followed[0] != first[0], (first, followed)
        assert grain() == first, (first, followed, grain())

        # --- A library brush replaced and duplicated from its row's menu, again and again
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_draw(mode='FREEHAND')\n"
           "ops.brush.preset_load(preset='Pencil', library='1', target='TOOL')\n_oanim.brush_settings_open(True, True)", 0.9)
        names = "[p['name'] for p in oanim.assets.brush_presets(True) if p['name'].startswith('Marker')]"
        assert get(names) == ["Marker"]
        for i, down in enumerate((31, 48, 48)):
            r = get("_oanim.brush_window_places()")["brush:Marker"]
            menu((r[0] + r[2]) / 2, (r[1] + r[3]) / 2, down)
            go("pass", 0.1)
            assert proc.poll() is None, "closed by %d" % i
        assert len(get(names)) == 3, get(names)
        r = get("_oanim.brush_window_places()")["window"]
        click(r[2] - 12, r[1] + 10)

        # --- A tile's Delete takes that layer alone, whatever is picked
        go("ops.wm.read_homefile(confirmed='1')\nL.active.name = 'Other'\nfor i, n in enumerate(('one', 'two', 'three')):\n"
           "    ops.layer.new(); L.active.name = n\n"
           "    L.active.add_curve([(i * .3, 0), (i * .3 + .2, 0), (i * .3 + .2, .3)], closed=True, fill=True)\n"
           "by = {l.name: l for l in L.all()}\nL.active = by['one']\nfor n in ('one', 'two', 'three'): by[n].selected = True\n"
           "ops.layer.wrap_in_switch()\nfor l in L.all(): l.selected = l.name in ('Other', 'three', 'Switch 1')", 1.0)
        menu(1247, 780, -13)
        assert sorted(get("[l.name for l in L.all()]")) == ["Other", "Switch 1", "three", "two"], get("[l.name for l in L.all()]")

        # --- Esc and a right click put a dragged midpoint back
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new_gradient()\nwm.properties_tab('GRADIENT')", 0.5)
        for end in ("Escape", "right", ""):
            before = len(steps())
            drag((1472, 523), (30, 0), end)
            middle = find(saved(), "midpoint")
            assert (len(steps()) == before) == bool(end), (end, steps())
            assert (not middle or all(abs(m - .5) < 1e-6 for m in middle)) == bool(end), (end, middle)

        # --- A right click lets go of a mask card dragged, as Esc does
        go("ops.wm.read_homefile(confirmed='1')\nL.active.name='a'\nfor n in 'bc': ops.layer.new(); L.active.name=n\n"
           "for n in 'ab': ops.mask.add(layer=str(L.active.id), sources=n, kind='SHAPE')\nwm.properties_tab('MASKING')", 0.5)
        click(1392, 453)
        click(1392, 482)
        for end in ("right", ""):
            before, was = len(steps()), find(saved(), "masks")
            drag((1575, 454), (0, 36), end)
            assert (len(steps()) == before) == bool(end), (end, steps())
            assert (find(saved(), "masks") == was) == bool(end), end

        # --- A split area shows what the one it came from shows; a workspace duplicated is that workspace
        go("ops.wm.read_homefile(confirmed='1')", 0.6)
        mouse(700, 400)
        go("wm.mouse_simulate(700, 400, wheel=3)", 0.8)
        menu(14, 39, 56)
        views = [a for a in find(saved(), "areas")[0] if a.get("type") == "VIEWPORT"]
        assert len(views) == 2 and views[0]["zoom"] > 0, views
        assert [views[1][k] for k in ("zoom", "center")] == [views[0][k] for k in ("zoom", "center")], views
        menu(277, 10, 56)
        time.sleep(0.5)
        one, two = saved()["document"]["workspaces"]["list"][:2]
        assert two["name"] == "Basic.001", two["name"]

        def plain(tree):
            """A workspace without its areas' numbers, sizes rounded."""
            if isinstance(tree, dict):
                return {k: len(v) if k == "areas" and isinstance(v[0], int) else plain(v) for k, v in tree.items()
                        if k not in ("id", "name")}
            return [plain(x) for x in tree] if isinstance(tree, list) else round(tree, 1) if isinstance(tree, float) else tree
        assert plain(two) == plain(one), (plain(one), plain(two))

        # --- Esc in the script editor keeps what was typed
        go("ops.wm.read_homefile(confirmed='1')\nops.text.new()", 0.6)
        click(396, 10)
        time.sleep(0.6)
        click(900, 300)
        type_in("one")
        key("Escape")
        assert find(saved(), "body") == ["one"], find(saved(), "body")
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window copies: no GL, skipped")
else:
    in_a_window()
print("window copies: ok")
