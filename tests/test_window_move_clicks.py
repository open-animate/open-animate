"""Clicks that end a move (a private copy). G or S on keys and points is kept by a click and called off by a right click wherever
the mouse is by then: no button, row or menu of another editor under it takes the click too, nor the right click that lets go of a
card.
Run: OpenAnimate --background --python tests/test_window_move_clicks.py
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
    work = tempfile.mkdtemp(prefix="oanim_window_move_clicks_")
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

        # --- G and S on the timeline's keys, the mouse gone over another editor by the click
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new(); L.active.name = 'Ball'\n"
           "L.active.add_curve([(0, 0), (.3, 0), (.3, .3)], closed=True, fill=True)\ndoc.auto_key = True\n"
           "doc.frame_current = 20; L.active.location_x = 1\ndoc.frame_current = 0\nops.wm.tool_select()\n"
           "ops.wm.save_as_mainfile(filepath=%r)" % os.path.join(work, "ball.oanim"), 0.6)
        state = lambda: get("[wm.tool(), L.active.name, [l.visible for l in L.all()], _oanim.menu_open()]")
        VIEW, EYE, TOOL, ROW = (400, 500), (1534, 113), (30, 174), (1410, 113)
        for name, place, button in (("G", VIEW, 0), ("G", EYE, 0), ("S", TOOL, 0), ("S", VIEW, 1), ("G", ROW, 1)):
            go("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % os.path.join(work, "ball.oanim"), 0.3)
            click(264, 794)
            was, before = state(), steps()
            key(name)
            mouse(330, 794)
            mouse(*place)
            click(*place, button)
            new = steps()[len(before):]
            assert new == ([] if button else ["Move Keys" if name == "G" else "Scale Keys"]), (name, place, button, new)
            assert state() == was, (name, place, button, was, state())

        # --- A card let go of by a right click over another editor
        go("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nfor kind in ('MIRROR', 'RESAMPLE'):\n"
           "    ops.object.modifier_add(type='RESAMPLE')\nwm.properties_tab('MODIFIERS')" % os.path.join(work, "ball.oanim"), 0.6)
        for place in (VIEW, ROW):
            was, before = state(), steps()
            drag((1575, 398), (place[0] - 1575, place[1] - 398), "right")
            assert steps() == before and state() == was, (place, was, state(), steps())

        # --- G on points in the viewport, the mouse let out of it (Continuous Grab off, the copy's own setting)
        go("p = json.loads(_oanim.preferences_json()); p['continuous_grab'] = False; _oanim.preferences_load_json(json.dumps(p))")
        for place, button in ((EYE, 0), (ROW, 1)):
            go("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nops.mesh.select_all()" % os.path.join(work, "ball.oanim"), 0.5)
            mouse(700, 320)
            was, before = state(), steps()
            key("G")
            mouse(900, 300)
            mouse(*place)
            click(*place, button)
            time.sleep(0.2)
            assert steps()[len(before):] == ([] if button else ["Move"]), (place, button, steps())
            assert state() == was, (place, button, was, state())

        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window move clicks: no GL, skipped")
else:
    in_a_window()
print("window move clicks: ok")
