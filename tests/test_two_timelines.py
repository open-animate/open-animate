"""Two timelines side by side, each showing its own frames, as only a window shows them (a private copy): keys dragged, boxed,
moved with G and Shift D, the playhead scrubbed and a Preview Range drawn in one go by that one's frames, whichever is
drawn first.

Run: OpenAnimate --background --python tests/test_two_timelines.py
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

        def drag(start, end):
            mouse(*start)
            mouse(*start)
            mouse(*start, ", 0, True")
            for t in (.25, .5, .75, 1):
                mouse(start[0] + (end[0] - start[0]) * t, start[1] + (end[1] - start[1]) * t, ", None, True")
            mouse(*end, ", 0, False")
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

        def now():
            """The frame shown, the Preview Range, and each key's frame and whether it is picked."""
            copy = os.path.join(work, "now.oanim")
            go("ops.wm.save_copy(filepath=%r)" % copy, 0)
            with zipfile.ZipFile(copy) as z:
                saved = json.loads(z.read("document.json"))["document"]
            keys = lambda name, kind: [(k["frame"], bool(k.get("selected"))) for l in saved["layers"] if l["name"] == name
                                       for k in l.get(kind, ())]
            return {"frame": get("doc.frame_current"), "preview": get("[doc.use_preview_range, doc.frame_preview_start, "
                                                                      "doc.frame_preview_end]"),
                    "ball": keys("Ball", "position_keys"), "frames": keys("Frames", "frame_keys")}

        # --- A press belongs to the timeline it began in, and a key to the one under the mouse
        RULER, FRAMES, BALL = 410, 458, 500
        ball = lambda *picked: [(f, f in picked) for f in (0, 10, 20, 30)]
        picked = "ops.anim.keys_select_all()"
        wrong = []
        for what, code, gesture, expected in (
                ("a key dragged", "", lambda s: drag(at(s, 20, BALL), at(s, 24, BALL)),
                 {"ball": [(0, False), (10, False), (24, True), (30, False)]}),
                ("keys boxed", "", lambda s: drag(at(s, 15, BALL - 14), at(s, 35, BALL + 12)), {"ball": ball(20, 30)}),
                ("the playhead", "", lambda s: drag(at(s, 12, RULER), at(s, 30, RULER)), {"frame": 30}),
                ("a drawing's end", "", lambda s: drag((at(s, 20, 0)[0] - 8, FRAMES), (at(s, 25, 0)[0] - 8, FRAMES)),
                 {"frames": [(0, False), (10, False), (25, False)]}),
                ("G", picked, lambda s: modal("G", at(s, 20, BALL), at(s, 24, BALL)),
                 {"ball": [(0, True), (14, True), (24, True), (34, True)]}),
                ("Shift D", picked, lambda s: modal("D", at(s, 20, BALL), at(s, 25, BALL), shift=True),
                 {"ball": [(f, f % 10 == 5) for f in range(0, 40, 5)]}),
                ("Ctrl Alt P", "", lambda s: (mouse(*at(s, 5, BALL + 60)), key("P", ctrl=True, alt=True),
                                             drag(at(s, 5, BALL + 60), at(s, 30, BALL + 60))), {"preview": [True, 5, 30]})):
            for side in (0, 1):
                go("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nfor l in L.all(): l.selected = True\n"
                   "doc.frame_current = 12\nops.wm.tool_select()\nops.anim.keys_deselect_all()\n%s" % (path, code), 0.4)
                gesture(side)
                is_now = now()
                for name, value in expected.items():
                    if is_now[name] != value:
                        wrong.append((what, side, is_now[name]))
        assert not wrong, wrong

        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("two timelines: no GL, skipped")
else:
    in_a_window()
print("two timelines: ok")
