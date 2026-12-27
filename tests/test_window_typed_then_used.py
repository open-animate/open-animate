"""What is typed is used by the very next press (in a window, a private copy): a Size or a Sculpt Radius typed in the header, no
Enter, by the stroke drawn next; a row of the Operator Search clicked after words are typed runs it. And a colour's
eyedropper let go of with a right click opens no menu of what is under it.

Run with:  OpenAnimate --background --python tests/test_window_typed_then_used.py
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
    work = tempfile.mkdtemp(prefix="oanim_put_back_")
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
            go("wm.mouse_simulate(%f, %f%s)" % (x, y, more), 0.03)

        def click(x, y, button=0):
            for more in ("", ", %d, True" % button, ", %d, False" % button):
                mouse(x, y, more)
            time.sleep(0.08)

        def key(name, **held):
            go("wm.key_press_simulate(%r%s)" % (name, "".join(", %s=True" % k for k in held)), 0.12)

        def type_in(text):
            go("wm.text_simulate(%r)" % text, 0.12)

        def steps():
            names, at = get("list(wm.undo_history())")
            return names[:at + 1]

        def bones():
            return get("[{k: v for k, v in b.items() if not k.startswith('select')} for b in L.active.bones]")

        def path(places):
            mouse(*places[0])
            mouse(*places[0])
            mouse(*places[0], ", 0, True")
            for p in places[1:]:
                mouse(*p, ", None, True")
            mouse(*places[-1], ", 0, False")
            time.sleep(0.2)

        def typed(at, text):
            for _ in range(2):
                click(*at)
                time.sleep(0.1)
            key("A", ctrl=True)
            key("F13")  # (Ctrl is let go of with the next key.)
            type_in(text)

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)
        NEW = ("ops.wm.read_homefile(confirmed='1')\ndoc.frame_current = 0\nif L.active is None: ops.layer.new()\n"
               "L.active.add_primitive('BOX', [(.2, -.5), (1, .5)], fill=True)\nops.mesh.select_all()\n")

        # --- Size typed in the Draw tool's header, then a line drawn at once
        go(NEW + "ops.wm.tool_draw(mode='FREEHAND')\nops.draw.preset_load(name='Ink')\nwm.set_draw(line_width=8 / 540.)", 0.5)
        typed((115, 68), "20")
        assert abs(get("wm.draw_settings()['line_width']") * 540 - 8) < .1, "it was in use before it was done being typed"
        path([(400, 560), (450, 565), (500, 570), (600, 560)])
        assert get("L.active.shape_count") == 2
        drawn = get("L.active.shape_style(1)['line_width']") * 540
        assert abs(drawn - 20) < .2 and abs(get("wm.draw_settings()['line_width']") * 540 - 20) < .1, drawn

        # --- Sculpt's Radius typed, then a corner far from the pointer pulled along
        go(NEW + "ops.wm.tool_sculpt()\nwm.set_sculpt(radius=60, strength=1.)", 0.4)
        shown = lambda: get("[p[:2] for p in wm.points_shown(L.active)]")
        was = shown()
        typed((205, 68), "300")
        path([(954, 350), (900, 350), (860, 350)])
        assert max(abs(a[0] - b[0]) for a, b in zip(shown(), was)) > .05, (was, shown())

        # --- A row of the Operator Search clicked
        count = lambda: get("len(L.all())")
        go(NEW + "ops.wm.tool_select()", 0.3)
        n = count()
        mouse(670, 350)
        key("F3")
        time.sleep(0.3)
        type_in("new layer")
        time.sleep(0.3)
        click(723, 383)
        time.sleep(0.4)
        assert count() == n + 1 and not get("_oanim.operator_search_is_open()"), (n, count())

        # --- A colour's eyedropper let go of with a right click over the drawing
        go(NEW + "ops.wm.tool_select()\nwm.properties_tab('DOCUMENT')", 0.5)
        click(1486, 523)
        time.sleep(0.4)
        x0, y0, x1, y1 = get("_oanim.color_picker()['places']['eyedropper']")
        click((x0 + x1) / 2, (y0 + y1) / 2)
        time.sleep(0.2)
        mouse(499, 350)
        click(499, 350, 1)
        time.sleep(0.3)
        assert get("_oanim.menu_open()") is None, get("_oanim.menu_open()")
        key("Escape")
        click(499, 350, 1)
        time.sleep(0.3)
        assert get("_oanim.menu_open()"), "the canvas's own menu"
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window typed then used: no GL, skipped")
else:
    in_a_window()
print("window typed then used: ok")
