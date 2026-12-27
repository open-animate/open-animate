"""Two timelines side by side with the Timing chart under each, as only a window shows them (a private copy): a tick dragged,
Alt S and a Shift blend in one go by that one's frames, whichever is drawn first.

Run: OpenAnimate --background --python tests/test_two_timeline_charts.py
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
    work = tempfile.mkdtemp(prefix="oanim_two_timelines_")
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

        def key(name, **held):
            go("wm.key_press_simulate(%r%s)" % (name, "".join(", %s=True" % k for k in held)), 0.1)
            if held:
                # (Its Ctrl or Shift is held until another event says it is not.)
                go("wm.key_press_simulate('Left Shift')", 0.05)

        def steps():
            names, at = get("list(wm.undo_history())")
            return names[:at + 1]

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)

        # A drawing moved by keys, and a layer of drawings of its own.
        go("ops.wm.read_homefile(confirmed='1')\ndoc.auto_key = True\ndoc.frame_end = 60\n"
           "A = L.active; A.name = 'Ball'\n"
           "A.add_curve([(-.1, -.1), (.1, -.1), (.1, .1), (-.1, .1)], closed=True, fill=True)\n"
           "for f, x in ((10, .5), (20, 1), (30, -.4)):\n    doc.frame_current = f; A.location_x = x\n"
           "ops.layer.new_fbf_vector(); L.active.name = 'Frames'\n"
           "for f in (0, 10, 20):\n    doc.frame_current = f\n    f and ops.fbf.drawing_new(mode='BLANK')\n"
           "    L.active.add_curve([(f * .1, 0), (f * .1 + .3, 0), (f * .1, .3)], closed=True, fill=True)", 0.3)
        path = os.path.join(work, "laid.oanim")
        go("ops.wm.save_copy(filepath=%r)" % path)
        with zipfile.ZipFile(path) as z:
            files = {n: z.read(n) for n in z.namelist()}
        data = json.loads(files["document.json"])
        data["document"]["workspaces"] = {"active": 0, "viewport": 1, "list": [
            {"name": "Layout", "kind": "LAYOUT", "floating": [],
             "areas": [{"id": 1, "type": "VIEWPORT"}, {"id": 2, "type": "TIMELINE", "frames": [0, 50]},
                       {"id": 3, "type": "TIMELINE", "frames": [-20, 80]}],
             "layout": {"split": "Y", "ratio": 0.4, "parts": [
                 {"areas": [1], "central": True},
                 {"split": "X", "ratio": 0.5, "parts": [{"areas": [2]}, {"areas": [3]}]}]}}]}
        files["document.json"] = json.dumps(data).encode()
        with zipfile.ZipFile(path, "w") as z:
            for name, text in files.items():
                z.writestr(name, text)

        def at(side, frame, y):
            """A frame's place in the left timeline (0) or the right (1), which shows twice as many."""
            return 1096 + 6.3 * frame if side else 169 + 12.6 * frame, y

        def drag(start, end, held=""):
            mouse(*start, ", None, None" + held)
            mouse(*start, ", None, None" + held)
            mouse(*start, ", 0, True" + held)
            for t in (.25, .5, .75, 1):
                mouse(start[0] + (end[0] - start[0]) * t, start[1] + (end[1] - start[1]) * t, ", None, True" + held)
            mouse(*end, ", 0, False" + held)
            time.sleep(0.1)

        def modal(name, start, end, **held):
            """A key pressed over the timeline, the mouse moved and clicked."""
            mouse(*start)
            mouse(*start)
            key(name, **held)
            for t in (.25, .5, .75, 1):
                mouse(start[0] + (end[0] - start[0]) * t, start[1])
            mouse(*end, ", 0, True")
            mouse(*end, ", 0, False")
            time.sleep(0.1)

        # --- A tick, Alt S and a Shift blend come out alike in both
        chart = os.path.join(work, "chart.oanim")
        go("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nL.active = L['Ball']\n"
           "for f, x, y in ((10, .5, .3), (20, 1.5, .3), (30, 2.5, .3)):\n"
           "    doc.frame_current = f; L.active.location_x = x; L.active.location_y = y\n"
           "doc.frame_current = 20\nL.active.keyframe_delete('position', 20)\ndoc.frame_current = 12\n"
           "ops.wm.save_copy(filepath=%r)" % (path, chart), 0.3)
        came = {}
        for what in ("tick", "Alt S", "blend"):
            for side in (0, 1):
                go("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nfor l in L.all(): l.selected = True\n"
                   "L.active = L['Ball']\ndoc.motion_paths = True\nops.wm.tool_motion_path()\n"
                   "ops.anim.motion_path_select(layer=str(L['Ball'].id), frame='20')" % chart, 0.5)
                x0, y0, x1, y1, first, frames_px = get("[list(p) for p in _oanim.timeline_places()][%d]" % side)
                x_of, y = lambda f: x0 + (f - first) / frames_px, y1 + 15
                if what == "blend":
                    # (An even stretch has nothing to smooth.)
                    go("ops.anim.motion_path_scale_spacing(factor='3', size='4', proportional='1')", 0.3)
                was = get("[(setattr(doc, 'frame_current', f), L['Ball'].location_x)[1] for f in range(11, 30)]")
                go("doc.frame_current = 12")
                if what == "tick":
                    drag((x_of(10 + 10 * (was[9] - .5)), y), (x_of(26), y))
                elif what == "Alt S":
                    modal("S", (x_of(30), y), (x_of(35), y), alt=True)
                else:
                    mouse(x_of(13), y, ", shift=True")
                    drag((x_of(13), y), (x_of(25), y), ", shift=True")
                came[what, side] = get("[(setattr(doc, 'frame_current', f), L['Ball'].location_x)[1] for f in range(11, 30)]")
                assert max(abs(a - b) for a, b in zip(was, came[what, side])) > .02, (what, side, "nothing changed")
        apart = {what: max(abs(a - b) for a, b in zip(came[what, 0], came[what, 1])) for what in ("tick", "Alt S", "blend")}
        assert abs(came["tick", 0][9] - 2.1) < .05 and max(apart.values()) < .03, (apart, came["tick", 0][9])

        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("two timeline charts: no GL, skipped")
else:
    in_a_window()
print("two timeline charts: ok")
