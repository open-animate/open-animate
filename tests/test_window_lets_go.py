"""What Esc, a right click and a plain click leave as it was (a private copy): a number dragged in a popover, which stays open; a
drag across the shelf's tiles; an action's Frame, whose bone stays too, and its key dot keys it; a gradient's midpoint clicked beside
its middle; and a brush dragged in its list, whose Delete question answered by Esc is over.
Run: OpenAnimate --background --python tests/test_window_lets_go.py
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
    work = tempfile.mkdtemp(prefix="oanim_window_lets_go_")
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

        # --- Esc while a popover's number is dragged puts it back, the popover left open; again, it closes
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_select()", 0.6)
        size = lambda: get("wm.overlays()")["point_size"]
        was = size()
        click(1238, 39)
        time.sleep(0.2)
        drag((1124, 365), (40, 0), "Escape")
        assert size() == was and get("_oanim.menu_open()"), (was, size(), get("_oanim.menu_open()"))
        key("Escape")
        assert not get("_oanim.menu_open()")

        # --- Esc lets go of a drag across the shelf's tiles
        go("ops.wm.read_homefile(confirmed='1')\nfor i, n in enumerate(('one', 'two', 'three')):\n"
           "    ops.layer.new(); L.active.name = n\n"
           "    L.active.add_curve([(i * .3, 0), (i * .3 + .2, 0), (i * .3 + .2, .3)], closed=True, fill=True)\n"
           "for l in L.all(): l.selected = l.name in ('one', 'two', 'three')\nops.layer.wrap_in_switch()", 1.0)
        for end in ("Escape", ""):
            before = len(steps())
            drag((1092, 780), (78, 0), end)
            assert (len(steps()) == before) == bool(end), (end, steps())
        # --- An action's Frame dragged and let go of with Esc or a right click; its key dot
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.select_none()\nops.layer.new_bone()\nL.active.name = 'Rig'\n"
           "ops.armature.bone_add(name='B', head_x='0', head_y='0', tail_x='1', tail_y='0')\nL.active.select_bone('B')\n"
           "ops.armature.bone_turn_action_new()\ndoc.frame_current = 0\nops.anim.action_set(name='')\n"
           "ops.anim.action_new(name='nod')\nops.anim.action_set(name='')\ndoc.frame_current = 12\n"
           "L.active.bone_set('B', angle=-.4)\nwm.properties_tab('ARMATURE')\nops.wm.save_copy(filepath='x.oanim')", 0.7)
        if get("_oanim.header_rows()"):
            click(1425, 441)
        for end in ("Escape", "right", ""):
            for y in (500, 523):
                before, was = len(steps()), saved()
                drag((1471, y), (30, 0), end)
                now = saved()
                assert (len(steps()) == before) == bool(end), (end, y, steps())
                assert (find(now, "bones") == find(was, "bones") and find(now, "action_plays") == find(was, "action_plays")) == \
                    bool(end), (end, y)
                if not end:
                    go("ops.ed.undo()\ndoc.frame_current = 12", 0.3)
        before = len(steps())
        click(1509, 523)
        assert len(steps()) == before + 1, steps()
        assert find(saved(), "frame_keys"), find(saved(), "action_plays")

        # --- A midpoint clicked beside its middle stays where it is
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new_gradient()\nwm.properties_tab('GRADIENT')", 0.5)
        before = len(steps())
        for x in (1472, 1476, 1469):
            click(x, 523)
        assert len(steps()) == before and not [m for m in find(saved(), "midpoint") if m != 0.5], (steps(), find(saved(), "midpoint"))

        # --- A taper's length dragged and let go of with Esc or a right click: the taper goes on changing nothing
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new()\nops.wm.tool_draw(mode='FREEHAND')\n"
           "ops.draw.preset_load(name='Ink')\n"
           "ops.draw.stroke(samples=';'.join('%f,%f,.9,%f' % (-1 + i * .04, .05 * (i % 5), i * .01) for i in range(30)), pixel='0.01')\n"
           "ops.wm.tool_select()\nops.mesh.select_all()\n_oanim.brush_settings_advanced_set(True)\nwm.brush_settings_open()", 0.6)
        click(545, 275)
        time.sleep(0.3)
        for y in (333, 359):
            for end in ("Escape", "right", ""):
                before, was = len(steps()), find(saved(), "dynamics")
                drag((930, y), (60, 0), end)
                now = find(saved(), "dynamics")
                assert (len(steps()) == before and now == was) == bool(end), (y, end, steps(), was, now)
            go("ops.ed.undo()", 0.3)
        key("Escape")

        # --- A brush dragged in its list and let go of by Esc or a right click; its Delete question closed by Esc
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_draw(mode='FREEHAND')\n"
           "ops.brush.preset_load(preset='Pencil', library='1', target='TOOL')\n_oanim.brush_settings_open(True, True)", 0.9)
        places = lambda: get("_oanim.brush_window_places()")
        names = lambda: get("[p['name'] for p in oanim.assets.brush_presets(True)]")
        middle = lambda n: ((places()[n][0] + places()[n][2]) / 2, (places()[n][1] + places()[n][3]) / 2)
        was = names()
        for end in ("Escape", "right"):
            a = middle("brush:Ink")
            drag(a, (0, middle("brush:Mouse")[1] - a[1] + 10), end)
            assert names() == was, (end, names())
            if get("_oanim.menu_open()"):
                key("Escape")
        assert places(), "the window closed"
        click(*middle("add"))
        time.sleep(0.4)
        new, = [n for n in names() if n not in was]
        assert "brush:" + new in places(), (new, list(places()))
        menu(*middle("brush:" + new), -12)
        assert get("_oanim.menu_open()"), "no question"
        key("Escape")
        time.sleep(0.3)
        assert not get("_oanim.menu_open()") and new in names(), (get("_oanim.menu_open()"), names())
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window lets go: no GL, skipped")
else:
    in_a_window()
print("window lets go: ok")
