"""Finished first, or put back whole (in a window, a private copy): a clip's After End already picked is picked again without
harm; a name being typed is its own step before a tool's shortcut (Ctrl J) runs; a text layer's words typed are one step; a
brush's Hue Shift and a bone's Tail, dragged and put back with Esc, leave no step.
Run: OpenAnimate --background --python tests/test_finished_first.py
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

import _oanim

MEDIA = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "media")


def in_a_window():
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_finished_")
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


        # --- A clip's After End picked again as it is: nothing happens to the app
        go("ops.wm.read_homefile(confirmed='1')\nops.media.add(filepath=%r)" % os.path.join(MEDIA, "still.png"), 0.6)
        x0, y0, x1, y1, first, frames = get("[list(a) for a in _oanim.timeline_places()]")[0]
        clip = "L.active.media_clips[0]"
        start = get(clip + "['start']")
        x = x0 + (start + .6 - first) / frames
        n = len(steps())
        click(x, 784, 1)
        menu = get("_oanim.menu_open()")
        assert menu, "no menu on the clip"
        mouse(menu[0] + 40, menu[1] + 116)
        time.sleep(0.4)
        sub = get("_oanim.menu_open()")
        assert sub and sub != menu, (menu, sub)
        mouse(menu[2] - 5, menu[1] + 116)
        mouse(sub[0] + 20, menu[1] + 116)
        click(sub[0] + 40, sub[1] + 14)
        time.sleep(0.5)
        assert proc.poll() is None, "the app closed"
        assert get("_oanim.menu_open()") is None and get(clip + "['end']") == "HOLD", get(clip)

        # --- A name being typed is its own step before a tool's shortcut runs
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new_raster()\nwm.properties_tab('LAYER')\n"
           "ops.wm.tool_select()\nops.raster.select_all()\nassert ops.raster.fill() == {'FINISHED'}", 0.7)
        n = len(steps())
        click(1535, 426)
        type_in("Zed")
        assert "Zed" in get("L.active.name"), get("L.active.name")
        mouse(600, 300)
        key("J", ctrl=True)
        time.sleep(0.2)
        assert steps()[n:] == ["Change Name", "Copy to New Layer"], steps()[n:]
        names = get("[l.name for l in L.all()]")
        key("Escape")
        assert get("[l.name for l in L.all()]") == names, "typing went on on another layer"

        # --- A text layer's words typed: one step, as the box is left; closing or a dropped file leaves it first
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new_text()\nwm.properties_tab('TEXT')", 0.7)
        words = "''.join(r['text'] for r in _oanim.layer_text_runs(L.active.id))"
        n, was = len(steps()), get(words)
        click(1525, 410)
        for letter in "abc":
            type_in(letter)
        assert get(words) != was and len(steps()) == n, (get(words), steps()[n:])
        mine = os.path.join(work, "mine.oanim")
        typed = get(words)
        click(1500, 326)  # (Its panel's header row, beside the name.)
        time.sleep(0.2)
        assert steps()[n:] == ["Edit Text"], steps()[n:]
        go("ops.ed.undo()", 0.3)
        assert get(words) == was
        go("ops.wm.save_as_mainfile(filepath=%r)" % mine, 0.4)
        click(1525, 410)
        type_in("d")
        still = os.path.join(work, "other.oanim")
        shutil.copy(mine, still)
        go("wm.drop_simulate(%r, 500, 400)" % still, 0.6)
        assert get("list(_oanim.file_state())") == [mine, True] and get(words) != was, "opened over the words"
        key("Escape")

        # --- A bone's Tail dragged by its second number and put back
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new_bone()\nops.armature.bone_add(name='a', head_x='0.123', "
           "head_y='0.217', tail_x='.71', tail_y='.333')\nwm.properties_tab('BONE')", 0.7)
        for y in (455, 480):
            n, was = len(steps()), bones()
            drag((1555, y), (24, 0), "")
            assert len(steps()) == n + 1 and bones() != was, (y, steps()[n:])
            go("ops.ed.undo()", 0.3)
            for end in ("Escape", "right"):
                was = bones()
                drag((1555, y), (24, 0), end)
                assert len(steps()) == n and bones() == was, (y, end, steps()[n:])

        # --- A brush's Hue Shift dragged up from nothing and put back: its random change goes too
        go("ops.wm.read_homefile(confirmed='1')\nL.active.add_curve([(-.5, 0), (0, .2), (.5, 0)], closed=False)\n"
           "ops.mesh.select_all()\nwm.brush_settings_open('SHAPES', 'SETTINGS')\n_oanim.brush_settings_advanced_set(True)", 1.0)
        x, y = get("_oanim.ui_window_rect('###oanim_brush_settings')")[:2]
        click(x + 70, y + 426)
        assert "Hue Shift" in get("_oanim.brush_settings_rows()['rows']"), get("_oanim.brush_settings_rows()['rows']")
        hue = "L.active.shape_brush(0)['dynamics'].get('hue')"
        n, was = len(steps()), get(hue)
        for end in ("Escape", "right"):
            drag((x + 520, y + 181), (24, 0), end)
            assert len(steps()) == n and get(hue) == was, (end, steps()[n:], get(hue))
        drag((x + 520, y + 181), (24, 0), "")
        assert len(steps()) == n + 1 and get(hue) != was, (steps()[n:], get(hue))
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("finished first: no GL, skipped")
else:
    in_a_window()
print("finished first: ok")
