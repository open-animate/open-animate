"""A press does one thing (a private copy): the right click that calls off a tick's drag or Alt S in the timeline's timing
chart opens no menu, over a key too, and one that calls nothing off does. And a render made in Pose on frame 0 says frame 0.
Run: OpenAnimate --background --python tests/test_window_spent_press.py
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
    work = tempfile.mkdtemp(prefix="oanim_spent_")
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

        def layout(areas, parts):
            """The file open now, opened again with its window laid out so."""
            path = os.path.join(work, "laid.oanim")
            go("ops.wm.save_copy(filepath=%r)" % path)
            with zipfile.ZipFile(path) as z:
                files = {n: z.read(n) for n in z.namelist()}
            data = json.loads(files["document.json"])
            data["document"]["workspaces"] = {"active": 0, "viewport": 1, "list": [
                {"name": "Layout", "kind": "LAYOUT", "areas": areas, "layout": parts, "floating": []}]}
            files["document.json"] = json.dumps(data).encode()
            with zipfile.ZipFile(path, "w") as z:
                for name, text in files.items():
                    z.writestr(name, text)
            return path

        # --- The timing chart: a path's ticks between its keys on 10, 30 and 45
        go("ops.wm.read_homefile(confirmed='1')\ndoc.auto_key = True\nA = L.active\nA.name = 'Ball'\n"
           "A.add_curve([(-.1, -.1), (.1, -.1), (.1, .1), (-.1, .1)], closed=True, fill=True)\n"
           "for f, x, y in ((10, -.5, .3), (30, 1.5, .3), (45, -.4, -.3)):\n"
           "    doc.frame_current = f\n    A.location_x, A.location_y = x, y\n"
           "doc.frame_current = 12\ndoc.motion_paths = True", 0.3)
        path = layout([{"id": 1, "type": "VIEWPORT", "center": [0.0, 0.0], "zoom": 120.0},
                       {"id": 2, "type": "TIMELINE", "frames": [-3, 60]}],
                      {"split": "Y", "ratio": .6, "parts": [{"areas": [1], "central": True}, {"areas": [2]}]})
        go("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % path, 1.0)
        pick = ("for l in L.all():\n    l.selected = True\nops.wm.tool_motion_path()\n"
                "ops.anim.motion_path_select(layer=str(L['Ball'].id), frame='20')")
        go(pick, 0.6)
        assert get("wm.timing_chart_rows()") == ["Ball"]
        keys_x, _, _, bottom, start, per_pixel = get("[list(p) for p in _oanim.timeline_places()]")[0]
        x_of = lambda frame: keys_x + (frame - start) / per_pixel
        lane = bottom + 15
        menu = lambda: get("_oanim.menu_open()")
        changes = lambda: get("list(wm.undo_history())")[1]

        def right(x, quick=False):
            if quick:  # (let go of on the very next frame)
                go("wm.mouse_simulate(%f, %f, 1, True)\nwm.mouse_simulate(%f, %f, 1, False)" % (x, lane, x, lane), 0.06)
            else:
                mouse(x, lane, ", 1, True")
                mouse(x, lane, ", 1, False")
            time.sleep(0.2)

        for end, quick in ((x_of(30) - 22, False), (x_of(30), False), (x_of(30), True)):
            # A tick dragged, and called off
            go(pick, 0.3)
            before = changes()
            mouse(x_of(20), lane)
            mouse(x_of(20), lane, ", 0, True")
            for t in (.3, .6, 1):
                mouse(x_of(20) + (end - x_of(20)) * t, lane, ", None, True")
            right(end, quick)
            mouse(end, lane, ", 0, False")
            assert menu() is None and changes() == before, ("a tick", end, quick, menu())
            # Alt S, and called off
            mouse(x_of(20) + 30, lane)
            key("S", alt=True)
            mouse(x_of(20) + 20, lane)
            mouse(end, lane)
            right(end, quick)
            assert menu() is None and changes() == before, ("Alt S", end, quick, menu())
        # With nothing to call off it opens the key's menu
        mouse(x_of(30), lane)
        right(x_of(30))
        assert menu(), "the key's menu"
        key("Escape")

        # --- F12 in Pose on frame 0
        go("doc.frame_current = 0\nwm.set_edit_mode('POSE')", 0.3)
        assert get("wm.edit_mode()") == "POSE"
        go("ops.render.render()", 1.5)
        said = [str(r) for r in get("[str(r) for r in wm.banner_report()]")]
        assert any("Rendered frame 0 " in r for r in said), said
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window spent press: no GL, skipped")
else:
    in_a_window()
print("window spent press: ok")
