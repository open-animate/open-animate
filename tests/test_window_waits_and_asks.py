"""Shortcuts wait while a menu is open, Tab goes on in Adjust Last Operation over the viewport, and saving over a file another
window has saved since asks first (a private copy).
Run: OpenAnimate --background --python tests/test_window_waits_and_asks.py
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

import _oanim

def in_a_window():
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_window_waits_")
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

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)
        menu = lambda: get("_oanim.menu_open()")
        count = lambda: get("len(list(L.all()))")

        # --- A menu open: a shortcut waits for it to be closed
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new()\n"
           "L.active.add_primitive('BOX', [(-1, -1), (1, 1)], fill=True)\nops.mesh.select_all()", 0.6)
        points = lambda: get("len(L.active.points)")
        picked = lambda: get("len(L.active.selected_edges)")
        had = points()
        assert had == 4, had
        mouse(500, 330)
        click(500, 330, 1)
        assert menu(), "the right-click menu"
        key("X")
        key("A", alt=True)
        assert menu() and points() == had and picked() == 4, "nothing behind it"
        key("Escape")
        assert not menu()
        key("A", alt=True)
        assert picked() == 0, "closed, they go on"

        # --- A popover isn't a menu: the drawing is worked on beside it
        go("ops.mesh.select_all()\nops.wm.tool_draw(mode='FREEHAND')", 0.6)
        click(1215, 68)
        time.sleep(0.4)
        assert menu(), "the popover"
        before = get("doc.frame_current")
        mouse(300, 400)
        key("Right")
        assert get("doc.frame_current") == before + 1, "a shortcut beside a popover"
        key("Escape")

        # --- A menu of plain rows is one too: the editor type's in a header, and Masking's Add Mask
        go("ops.wm.tool_select()\nwm.properties_tab('MASKING')", 0.4)
        for x, y in ((47, 39), (1485, 389)):
            frame = get("doc.frame_current")
            click(x, y)
            time.sleep(0.2)
            assert menu(), ("a menu of plain rows", x, y)
            mouse(500, 470)
            key("Right")
            assert menu() and get("doc.frame_current") == frame, ("nothing behind it", x, y)
            key("Escape")
            if menu():
                click(500, 470)
            assert not menu(), (x, y)
            key("Right")
            assert get("doc.frame_current") == frame + 1, "closed, they go on"

        # --- So is a tool's own menu, right-clicked in the toolbar
        frame = get("doc.frame_current")
        click(30, 283, 1)
        time.sleep(0.2)
        assert menu(), "Annotate's menu"
        for held in ({}, {"ctrl": True}):
            key("Z" if held else "Right", **held)
        assert menu() and get("doc.frame_current") == frame, "nothing behind it"
        key("Escape")
        if menu():
            click(500, 470)
        assert not menu()
        key("Right")
        assert get("doc.frame_current") == frame + 1, "closed, they go on"

        # --- Tab in Adjust Last Operation goes to the next field, not to the setup frame
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_select()", 0.6)
        go("ops.layer.new()\nL.active.add_primitive('BOX', [(-1, -1), (1, 1)], fill=True)\nops.mesh.select_all()", 0.4)
        mouse(500, 330)
        go("C = oanim.wm\nC.event_simulate('D', shift=True, area='Viewport')", 0.3)
        key("Return")
        key("F9")
        time.sleep(0.4)
        fields = get("_oanim.action_panel_fields()")
        assert len(fields) >= 2, fields
        frame, middle = get("doc.frame_current"), lambda f: ((f[0] + f[2]) / 2, (f[1] + f[3]) / 2)
        corner = lambda: get("max(tuple(p.pos) if hasattr(p, 'pos') else tuple(p[0:2]) for p in L.active.points)")
        x0, y0 = corner()
        click(*middle(fields[0]))
        go("wm.text_simulate('3')", 0.2)
        key("Tab")
        assert get("doc.frame_current") == frame, "Tab stays in the panel"
        go("wm.text_simulate('2')", 0.2)
        key("Return")
        x1, y1 = corner()
        assert abs(x1 - x0 - 3) < 1e-3 and abs(y1 - y0 - 2) < 1e-3, ("both typed in turn", (x0, y0), (x1, y1))
        mouse(500, 330)
        key("Tab")
        assert get("doc.frame_current") != frame, "over the canvas it is Edit and Pose as ever"

        # --- Saving over what another window saved since asks first
        path, waiting = os.path.join(work, "shared.oanim"), lambda: get("_oanim.confirm_waiting()")
        size = lambda: os.stat(path).st_mtime_ns
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new()\nops.wm.save_as_mainfile(filepath=%r)" % path, 0.6)
        go("ops.layer.new()", 0.3)
        mine = size()
        key("S", ctrl=True)
        assert waiting() == "" and size() != mine, "its own file, with nothing new in it, is saved"

        def saved_elsewhere():
            go("ops.layer.new()", 0.3)
            with open(path, "ab") as f:
                f.write(b" ")
            return size()

        other = saved_elsewhere()
        key("S", ctrl=True)
        assert waiting() == "wm.save_mainfile" and size() == other, "asked, and nothing written"
        key("Escape")
        assert waiting() == "" and size() == other
        key("S", ctrl=True)
        time.sleep(0.3)
        at = menu()
        click(at[0] + 40, at[3] - 18)
        time.sleep(0.4)
        assert waiting() == "" and size() != other, "Save Anyway writes it"
        done = size()
        go("ops.layer.new()", 0.3)
        key("S", ctrl=True)
        assert waiting() == "" and size() != done, "and it is this window's file again"
        # A copy saved onto the project's own file is this window's writing too.
        go("ops.layer.new()\nops.wm.save_copy(filepath=%r)" % path, 0.3)
        go("ops.layer.new()", 0.3)
        done = size()
        key("S", ctrl=True)
        assert waiting() == "" and size() != done, "asked after its own Save Copy"
        # Quitting's Save asks as well, and stays when given up; a script says it knows with confirmed.
        other = saved_elsewhere()
        go("ops.wm.open_mainfile(filepath=%r)" % path, 0.5)
        at = menu()
        assert waiting() == "wm.open_mainfile", waiting()
        click(at[0] + 30, at[3] - 18)
        time.sleep(0.4)
        assert waiting() == "wm.save_mainfile" and size() == other, waiting()
        key("Escape")
        assert waiting() == "" and size() == other and count() == 8, (waiting(), count())
        go("assert ops.wm.save_mainfile(confirmed='1') == {'FINISHED'}", 0.3)
        assert size() != other
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window waits and asks: no GL, skipped")
else:
    in_a_window()
print("window waits and asks: ok")
